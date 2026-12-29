"""
Our World in Data Fetcher
CO2, energy, health, poverty, GDP per capita, democracy data for all countries.
Chart data comes from the public OWID grapher CSV endpoint
(https://ourworldindata.org/grapher/<slug>.csv) - no API key required. The GitHub JSON
datasets (owid/co2-data, owid/energy-data) this script used to read no longer exist (HTTP 404).
"""
import csv
import io
import sys
import json
import os
import requests
from datetime import date
from typing import Dict, Any, Optional, List
from urllib.parse import parse_qsl

import fincept_connector as fc

INDICATOR_URL = "https://api.ourworldindata.org/v1/indicators/{id}.{part}.json"
SEARCH_URL = "https://ourworldindata.org/api/search"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)
session.headers.update({"Accept": "application/json"})


def _get(url: str, params: Dict = None) -> Any:
    """The answer to a request, or {"error", "code"}."""
    try:
        response = session.get(url, params=params, timeout=60)
        response.raise_for_status()
        return response
    except requests.exceptions.RequestException as e:
        if e.response is not None and e.response.status_code == 404:
            return {"error": f"Our World in Data has nothing at {url}", "code": "no_data"}
        message = fc.request_error("Our World in Data", e)
        return {"error": message, "code": fc.classify_error(message)}


def _years(start: Optional[str], end: Optional[str]) -> tuple:
    return int(start) if start else None, int(end) if end else None


def get_indicator(indicator: str, country: str = None, start: str = None, end: str = None) -> Any:
    """Data of any OWID chart (its name in the address, as search lists it) or indicator number."""
    if not str(indicator).isdigit():
        return get_grapher_data(str(indicator), "", "", country, start, end)
    parts = {}
    for part in ("metadata", "data"):
        answer = _get(INDICATOR_URL.format(id=indicator, part=part))
        if isinstance(answer, dict):
            return answer
        parts[part] = answer.json()
    about, data = parts["metadata"], parts["data"]
    places = {p["id"]: p for p in about["dimensions"]["entities"]["values"]}
    records = [[places[e]["name"], places[e].get("code") or "", y, v]
               for e, y, v in zip(data["entities"], data["years"], data["values"]) if e in places]
    return _table(records, about.get("name") or f"Indicator {indicator}", about.get("unit") or "", str(indicator),
                  INDICATOR_URL.format(id=indicator, part="data"), country, start, end)


def search_indicators(query: str) -> Any:
    """Search OWID's charts by keyword: the "chart" of a result is what indicator takes."""
    answer = _get(SEARCH_URL, {"q": query})
    if isinstance(answer, dict):
        return answer
    found = answer.json()
    rows = [{"title": r.get("title"), "chart": f"{r.get('slug')}{r.get('queryParams') or ''}",
             "subtitle": r.get("subtitle"), "source": r.get("source"), "url": r.get("url")}
            for r in found.get("results") or [] if r.get("type") in ("chart", "multiDimView")]
    if not rows:
        return {"error": f"No chart found for '{query}'", "code": "no_data"}
    return {"success": True, "query": query, "count": len(rows), "data": rows,
            "note": f"The first {len(rows)} of {found.get('nbHits') or len(rows)} results"}


# command -> (grapher chart slug, title, unit when OWID does not say it)
GRAPHER_CHARTS = {
    "co2": ("annual-co2-emissions-per-country", "Annual CO2 emissions", "tonnes"),
    "co2_per_capita": ("co-emissions-per-capita", "CO2 emissions per capita", "tonnes per person"),
    "energy": ("primary-energy-cons", "Primary energy use", "terawatt-hours"),
    "life_expectancy": ("life-expectancy", "Life expectancy at birth", "years"),
    "poverty": ("share-of-population-in-extreme-poverty", "Share of population in extreme poverty", "%"),
    "gdp_per_capita": ("gdp-per-capita-worldbank", "GDP per capita, PPP", "constant international-$"),
    "democracy": ("electoral-democracy-index", "Electoral democracy index", "V-Dem, 0-1"),
}
GRAPHER_CSV_URL = "https://ourworldindata.org/grapher/{slug}.csv"
GRAPHER_METADATA_URL = "https://ourworldindata.org/grapher/{slug}.metadata.json"


def _chart_metadata(slug: str, params: Dict) -> tuple:
    """(title, unit) of a chart in OWID's own words: a price base or a poverty line changes there first."""
    answer = _get(GRAPHER_METADATA_URL.format(slug=slug), params)
    if isinstance(answer, dict):
        return "", ""
    try:
        about = answer.json()
        first = next(iter(about.get("columns", {}).values()), {})
        return about.get("chart", {}).get("title") or "", first.get("unit") or ""
    except ValueError:
        return "", ""


def get_grapher_data(chart: str, title: str, unit: str, country: str = None, start: str = None,
                     end: str = None) -> Any:
    """Fetch an OWID chart's data (its first series) and return [{country, year, value}] rows.

    country: entity name or ISO-3 code, case-insensitive ('United States', 'USA', 'World').
             Empty / 'all' returns every entity.
    start/end: inclusive year bounds.
    """
    slug, _, view = chart.partition("?")
    params = dict(parse_qsl(view))
    url = GRAPHER_CSV_URL.format(slug=slug)
    response = _get(url, {**params, "csvType": "full", "useColumnShortNames": "true"})
    if isinstance(response, dict):
        return response
    reader = csv.reader(io.StringIO(response.text))
    header = next(reader, None)
    if not header or len(header) < 4:
        return {"error": f"OWID chart '{slug}' has no table of countries and years", "code": "not_supported"}
    chart_title, chart_unit = _chart_metadata(slug, params)
    # entity, code, year, <value column>, [extras...]
    return _table([r for r in reader if len(r) >= 4], title or chart_title or slug, chart_unit or unit, chart, url,
                  country, start, end)


def _table(records: List[List[Any]], title: str, unit: str, chart: str, url: str, country: str = None,
           start: str = None, end: str = None) -> Any:
    """[entity, code, year, value] records of one country (or all) as the answer of a command."""
    wanted = (country or "").strip().lower()
    all_entities = wanted in ("", "all")
    try:
        start_year, end_year = _years(start, end)
    except ValueError:
        return {"error": "Start and end must be years, for example 2000 2023", "code": "bad_args"}

    rows = []
    entities = set()
    for rec in records:
        entities.add(rec[0])
        if not all_entities and rec[0].lower() != wanted and rec[1].lower() != wanted:
            continue
        year, value = fc.number(rec[2]), fc.number(rec[3])
        if not isinstance(year, int) or not isinstance(value, (int, float)):
            continue  # a chart by day, or a missing observation: a gap stays a gap
        if (start_year and year < start_year) or (end_year and year > end_year):
            continue
        rows.append({"country": rec[0], "year": year, "value": value})

    if not rows:
        close = sorted(e for e in entities if wanted in e.lower())[:10]
        return {"error": f"No {title} data for '{country or 'all'}' in the requested range", "code": "no_data",
                "suggestions": close or sorted(entities)[:20]}

    out = {
        "success": True,
        "title": f"{title} ({unit})" if unit else title,
        "unit": unit,
        "frequency": "Annual",
        "country": "All" if all_entities else rows[0]["country"],
        "chart": chart,
        "count": len(rows),
        "fields": ["country", "year", "value"],
        "data": rows,
        "source": "Our World in Data",
        "url": url,
    }
    # An annual figure for a year that is not over (poverty in the world, for one) is an estimate.
    if any(r["year"] >= date.today().year for r in rows):
        out["projections_from"] = date.today().year
    return out


def get_co2_data(country: str = "World", start: str = None, end: str = None) -> Any:
    """Annual CO2 emissions for a country (name as in OWID: 'United States', 'Germany', 'World')."""
    return get_grapher_data(*GRAPHER_CHARTS["co2"], country, start, end)


def get_energy_data(country: str = "World", start: str = None, end: str = None) -> Any:
    """Primary energy consumption for a country (name as in OWID)."""
    return get_grapher_data(*GRAPHER_CHARTS["energy"], country, start, end)


def get_health_data(country: str = None, start: str = None, end: str = None) -> Any:
    """Health indicator: life expectancy at birth."""
    return get_grapher_data(*GRAPHER_CHARTS["life_expectancy"], country, start, end)


def get_poverty_data(country: str = None, start: str = None, end: str = None) -> Any:
    """Share of the population living in extreme poverty."""
    return get_grapher_data(*GRAPHER_CHARTS["poverty"], country, start, end)


def get_democracy_data(country: str = None, start: str = None, end: str = None) -> Any:
    """Electoral democracy index (V-Dem)."""
    return get_grapher_data(*GRAPHER_CHARTS["democracy"], country, start, end)


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    if not args:
        print(json.dumps({"error": "No command provided. Available: co2, co2_per_capita, energy, life_expectancy, poverty, gdp_per_capita, health, democracy, indicator, search"}))
        return

    command = args[0]

    # <command> [country] [start_year] [end_year]
    chart_commands = set(GRAPHER_CHARTS) | {"health"}
    if command in chart_commands:
        country = args[1] if len(args) > 1 else ("World" if command in ("co2", "energy", "co2_per_capita") else None)
        start = args[2] if len(args) > 2 else None
        end = args[3] if len(args) > 3 else None
        result = get_grapher_data(*GRAPHER_CHARTS["life_expectancy" if command == "health" else command],
                                  country, start, end)
    elif command == "indicator":
        # indicator <chart name or indicator number> [country] [start_year] [end_year]
        if len(args) < 2:
            result = {"error": "Usage: indicator <chart name or indicator number> [country] [start_year] [end_year]"}
        else:
            country = args[2] if len(args) > 2 else None
            start = args[3] if len(args) > 3 else None
            end = args[4] if len(args) > 4 else None
            result = get_indicator(args[1], country, start, end)
    elif command == "search":
        if len(args) < 2:
            result = {"error": "Usage: search <query>"}
        else:
            result = search_indicators(args[1])
    else:
        result = {"error": f"Unknown command: {command}. Available: co2, co2_per_capita, energy, life_expectancy, poverty, gdp_per_capita, health, democracy, indicator, search"}

    print(json.dumps(result))


if __name__ == "__main__":
    main()

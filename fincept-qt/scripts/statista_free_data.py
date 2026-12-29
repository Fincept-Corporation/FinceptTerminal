"""
Statista Free / IndexMundi Data Fetcher
Open/free statistics portals: IndexMundi and other free stat aggregators
for cross-country data (no key required).

Usage:
  ranking [indicator=gdp] [year] [limit=50]
"""
import sys
import json
import os
import requests
from typing import Dict, Any, Optional, List
import fincept_connector as fc
import world_bank_commodity_data as pink
import worldbank_data

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)
session.headers.update({
    "User-Agent": "FinceptTerminal/4.5 (support@finceptterminal.ai)",
    "Accept": "application/json"
})

WB_BASE = "https://api.worldbank.org/v2"

INDICATORS = {
    # Economy
    "gdp": "NY.GDP.MKTP.CD",
    "gdp_per_capita": "NY.GDP.PCAP.CD",
    "gdp_growth": "NY.GDP.MKTP.KD.ZG",
    "inflation": "FP.CPI.TOTL.ZG",
    "unemployment": "SL.UEM.TOTL.ZS",
    "current_account": "BN.CAB.XOKA.CD",
    "exports": "NE.EXP.GNFS.CD",
    "imports": "NE.IMP.GNFS.CD",
    "fdi_inflows": "BX.KLT.DINV.CD.WD",
    "external_debt": "DT.DOD.DECT.CD",
    "govt_debt": "GC.DOD.TOTL.GD.ZS",
    "budget_surplus": "GC.NLD.TOTL.GD.ZS",  # net lending (+) / borrowing (-), % of GDP
    # Demographics
    "population": "SP.POP.TOTL",
    "population_growth": "SP.POP.GROW",
    "birth_rate": "SP.DYN.CBRT.IN",
    "death_rate": "SP.DYN.CDRT.IN",
    "fertility_rate": "SP.DYN.TFRT.IN",
    "life_expectancy": "SP.DYN.LE00.IN",
    "infant_mortality": "SP.DYN.IMRT.IN",
    "urban_population": "SP.URB.TOTL.IN.ZS",
    # Energy & Environment
    "co2_per_capita": "EN.GHG.CO2.PC.CE.AR5",
    "electricity_access": "EG.ELC.ACCS.ZS",
    "renewable_energy": "EG.FEC.RNEW.ZS",
    # Social
    "literacy_rate": "SE.ADT.LITR.ZS",
    "internet_users": "IT.NET.USER.ZS",
    "gini_index": "SI.POV.GINI",
    "poverty_rate": "SI.POV.DDAY",
}

# name -> column of the World Bank Pink Sheet (world_bank_commodity_data.COMMODITIES)
COMMODITIES = {
    "gold": "gold",
    "silver": "silver",
    "crude_oil": "crude_oil_brent",
    "natural_gas": "natural_gas_us",
    "wheat": "wheat",
    "corn": "corn",
    "coffee": "coffee_arabica",
    "cotton": "cotton",
    "aluminum": "aluminum",
    "copper": "copper",
}


def _wb_request(country: str, indicator: str, year: int = None) -> Any:
    """[{year, value}] of a year, or of the latest year with a value; {"error": ...} on failure."""
    url = f"{WB_BASE}/country/{country}/indicator/{indicator}"
    params = {"format": "json", "per_page": 100, **({"date": str(year)} if year else {"mrnev": 1})}
    try:
        resp = session.get(url, params=params, timeout=30)
        resp.raise_for_status()
        data = resp.json()
    except requests.exceptions.RequestException as e:
        message = fc.request_error("World Bank API", e)
        return {"error": message, "code": fc.classify_error(message)}
    except ValueError:
        return {"error": "World Bank API returned a response that is not JSON", "code": "upstream_down"}
    rows = [{"year": fc.number(r.get("date")), "value": r.get("value")}
            for r in (data[1] if isinstance(data, list) and len(data) > 1 and data[1] else []) if r.get("value") is not None]
    return rows or {"error": f"The World Bank has no {indicator} for {country}" + (f" in {year}" if year else ""),
                    "code": "no_data"}


def get_country_stat(country: str = "US", indicator: str = "gdp", year: int = None) -> Any:
    ind_code = INDICATORS.get(indicator.lower(), indicator)
    data = _wb_request(country, ind_code, year)
    if isinstance(data, dict):
        return data
    return {"country": country, "indicator": indicator, "indicator_code": ind_code,
            "year": data[0]["year"], "data": data}


def get_ranking(indicator: str = "gdp", year: int = None, limit: int = 50) -> Any:
    """The first `limit` countries by an indicator, highest first."""
    ind_code = INDICATORS.get(indicator.lower(), indicator)
    result = worldbank_data.rank_countries(ind_code, year)
    if result["error"]:
        return {"error": f"World Bank API: {result['error']}"}
    records = [{"rank": r["rank"], "country": r["country"], "country_code": r["iso3"], "year": r["year"],
                "value": r["value"]} for r in result["data"][:limit]]
    return {"indicator": indicator, "indicator_code": ind_code,
            "year": result["year"], "count": len(records), "ranking": records}


def get_available_indicators() -> Any:
    return {
        "count": len(INDICATORS),
        "indicators": {k: {"world_bank_code": v} for k, v in INDICATORS.items()},
        "categories": {
            "economy": ["gdp", "gdp_per_capita", "gdp_growth", "inflation", "unemployment",
                        "current_account", "exports", "imports", "fdi_inflows",
                        "external_debt", "govt_debt", "budget_surplus"],
            "demographics": ["population", "population_growth", "birth_rate", "death_rate",
                              "fertility_rate", "life_expectancy", "infant_mortality",
                              "urban_population"],
            "energy_environment": ["co2_per_capita", "electricity_access", "renewable_energy"],
            "social": ["literacy_rate", "internet_users", "gini_index", "poverty_rate"]
        }
    }


def get_commodity_price(commodity: str = "gold", start_year: int = 2000,
                          end_year: int = None) -> Any:
    """Monthly prices from the World Bank Pink Sheet."""
    name = COMMODITIES.get(commodity.lower())
    if not name:
        return {"error": f"Unknown commodity '{commodity}'. Options: {list(COMMODITIES.keys())}"}
    end_year = end_year or int(fc.ago(fmt="%Y"))
    series = pink._many([name], start_year, end_year, {})
    series = series.get("data", {}).get(name, series)
    if "error" in series:
        return series
    return {"commodity": commodity, "indicator": series["title"], "unit": series["unit"],
            "start_year": start_year, "end_year": end_year, "source": "World Bank Pink Sheet",
            "count": len(series["data"]), "data": series["data"]}


def _profile(country: str, names: List[str], year: int = None) -> Dict[str, Any]:
    """{name: value} plus the year each value is for: indicators are not all published for the same year."""
    found = fc.parallel_map(lambda name: _wb_request(country, INDICATORS[name], year), {n: n for n in names})
    values = {n: r[0]["value"] if isinstance(r, list) else None for n, r in found.items()}
    years = {n: r[0]["year"] for n, r in found.items() if isinstance(r, list)}
    return {"values": values, "years": years, "failed": next((r for r in found.values() if isinstance(r, dict)), None)}


def get_demographic_data(country: str = "US", year: int = None) -> Any:
    p = _profile(country, ["population", "population_growth", "birth_rate", "death_rate", "fertility_rate",
                           "life_expectancy", "infant_mortality", "urban_population"], year)
    if not p["years"]:
        return p["failed"]
    return {"country": country, "year": max(p["years"].values()), "demographics": p["values"], "years": p["years"]}


def get_economic_data(country: str = "US", year: int = None) -> Any:
    p = _profile(country, ["gdp", "gdp_per_capita", "gdp_growth", "inflation", "unemployment", "exports", "imports"], year)
    if not p["years"]:
        return p["failed"]
    return {"country": country, "year": max(p["years"].values()), "economics": p["values"], "years": p["years"]}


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
    if command == "stat":
        country = args[1] if len(args) > 1 else "US"
        indicator = args[2] if len(args) > 2 else "gdp"
        year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_country_stat(country, indicator, year)
    elif command == "ranking":
        indicator = args[1] if len(args) > 1 else "gdp"
        year = _arg(args, 2)
        limit = int(_arg(args, 3, 50))
        result = get_ranking(indicator, int(year) if year else None, limit)
    elif command == "indicators":
        result = get_available_indicators()
    elif command == "commodity":
        commodity = args[1] if len(args) > 1 else "gold"
        start_year = int(args[2]) if len(args) > 2 else 2000
        end_year = int(args[3]) if len(args) > 3 and args[3] else None
        result = get_commodity_price(commodity, start_year, end_year)
    elif command == "demographic":
        country = args[1] if len(args) > 1 else "US"
        year = int(args[2]) if len(args) > 2 and args[2] else None
        result = get_demographic_data(country, year)
    elif command == "economic":
        country = args[1] if len(args) > 1 else "US"
        year = int(args[2]) if len(args) > 2 and args[2] else None
        result = get_economic_data(country, year)
    print(json.dumps(result))


if __name__ == "__main__":
    main()

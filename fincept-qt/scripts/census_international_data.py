"""
Census International Data Fetcher
US Census International Data: population, demographics, economic development indicators for all countries (IDB).
Estimates for past years, the bureau's projections for future ones (to 2100).

Commands (without a year: this year):
  countries
  projection [country=IN] [year] [sex=0]
  age_structure [country=IN] [year]
  birth_death [country=IN] [year]
  infant_mortality [country=IN] [year]
  life_expectancy [country=IN] [year] [sex=0]
"""
import sys
import json
import os
import requests
from typing import Dict, Any

import fincept_connector as fc

API_KEY = os.environ.get('CENSUS_API_KEY', '')
BASE_URL = "https://api.census.gov/data/timeseries/idb"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _make_request(endpoint: str, params: Dict = None) -> Any:
    if not API_KEY:
        return fc.missing_key("The Census Bureau API", "https://api.census.gov/data/key_signup.html",
                              "CENSUS_API_KEY", "a free API key")
    url = f"{BASE_URL}/{endpoint}"
    params = dict(params or {})
    params["key"] = API_KEY
    try:
        response = session.get(url, params=params, timeout=30, allow_redirects=False)
        if response.status_code in (301, 302) or response.headers.get("X-DataWebAPI-KeyError"):
            return {"error": "The Census API rejected the API key (CENSUS_API_KEY) - check it in Settings > Credentials",
                    "code": "auth_failed", "env_key": "CENSUS_API_KEY"}
        if response.status_code == 204:
            return {"error": "No data for this query (check the ISO-2 country code and year)", "code": "no_data"}
        response.raise_for_status()
        rows = response.json()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("The Census Bureau API", e, "CENSUS_API_KEY", API_KEY)}
    except ValueError:
        return {"error": "The Census Bureau API returned a response that is not JSON"}
    if not isinstance(rows, list) or len(rows) < 2:
        return {"error": "No data for this query (check the ISO-2 country code and year)", "code": "no_data"}
    header = rows[0]
    out = []
    for r in rows[1:]:
        rec = {}
        for k, v in zip(header, r):
            if k in ("NAME", "GENC", "GEO_ID"):
                rec[k] = v
            else:
                try:
                    f = float(v)
                    rec[k] = int(f) if f.is_integer() else f
                except (TypeError, ValueError):
                    rec[k] = v
        out.append(rec)
    return {"data": out, "count": len(out), "source": "US Census Bureau International Database"}


def _this_year() -> int:
    return int(fc.ago(fmt="%Y"))


def _five_year(country: str, year: int, fields: str) -> Any:
    return _make_request("5year", params={"get": f"NAME,GENC,{fields}", "GENC": country.upper(), "YR": str(year or _this_year())})


def get_countries() -> Any:
    return _make_request("5year", params={"get": "NAME,GENC,POP", "YR": str(_this_year())})


def get_population_projection(country: str, year: int = None, sex: str = "0") -> Any:
    """Total population (sex 0), male (1) or female (2) for a country and year (projections to 2100)."""
    field = {"1": "MPOP", "2": "FPOP"}.get(str(sex), "POP")
    return _five_year(country, year, f"{field},POP_DENS,GR,MEDAGE")


def get_age_structure(country: str, year: int = None) -> Any:
    """Population by single year of age (both sexes)."""
    return _make_request("1year", params={"get": "NAME,GENC,AGE,POP", "GENC": country.upper(),
                                          "YR": str(year or _this_year()), "SEX": "0"})


def get_birth_death_rates(country: str, year: int = None) -> Any:
    return _five_year(country, year, "CBR,CDR,TFR,RNI,NIM")


def get_infant_mortality(country: str, year: int = None) -> Any:
    return _five_year(country, year, "IMR,IMR_M,IMR_F,MR0_4")


def get_life_expectancy(country: str, year: int = None, sex: str = "0") -> Any:
    field = {"1": "E0_M", "2": "E0_F"}.get(str(sex), "E0,E0_M,E0_F")
    return _five_year(country, year, field)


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
    if command == "countries":
        result = get_countries()
    elif command == "projection":
        country = _arg(args, 1, "IN")
        year = int(_arg(args, 2) or 0)
        sex = _arg(args, 3, "0")
        result = get_population_projection(country, year, sex)
    elif command == "age_structure":
        country = _arg(args, 1, "IN")
        year = int(_arg(args, 2) or 0)
        result = get_age_structure(country, year)
    elif command == "birth_death":
        country = _arg(args, 1, "IN")
        year = int(_arg(args, 2) or 0)
        result = get_birth_death_rates(country, year)
    elif command == "infant_mortality":
        country = _arg(args, 1, "IN")
        year = int(_arg(args, 2) or 0)
        result = get_infant_mortality(country, year)
    elif command == "life_expectancy":
        country = _arg(args, 1, "IN")
        year = int(_arg(args, 2) or 0)
        sex = _arg(args, 3, "0")
        result = get_life_expectancy(country, year, sex)
    print(json.dumps(result))


if __name__ == "__main__":
    main()

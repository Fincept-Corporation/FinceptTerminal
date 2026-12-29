"""
US Census Bureau Data Fetcher
US Census Bureau API: ACS demographics, trade statistics, economic census,
and population estimates.

Commands (without a year: the newest the bureau has published; the answer names it):
  acs [variables] [geography] [year]
  trade [commodity] [country] [year]
  population [state] [year]
  housing [geography] [year]
  business [naics] [state] [year]
  datasets
"""
import sys
import json
import os
import requests
from datetime import date
from typing import Dict, Any

import fincept_connector as fc

API_KEY = os.environ.get('CENSUS_API_KEY', '')
BASE_URL = "https://api.census.gov/data"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _make_request(endpoint: str, params: Dict = None) -> Any:
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    if params is None:
        params = {}
    # The Census API now redirects every keyless request to missing_key.html (an empty 302 body,
    # which used to surface as the cryptic "Expecting value: line 1 column 1"). Say what is wrong.
    if not API_KEY:
        return {"error": "Census API key required. Set CENSUS_API_KEY (Settings > Credentials) - "
                         "free at https://api.census.gov/data/key_signup.html",
                "error_code": "MISSING_API_KEY"}
    params["key"] = API_KEY
    try:
        response = session.get(url, params=params, timeout=30, allow_redirects=False)
        if response.status_code in (301, 302, 303, 307, 308):
            target = response.headers.get("Location", "")
            if "invalid_key" in target or "missing_key" in target:
                return {"error": "Census API rejected the key (CENSUS_API_KEY invalid or not yet activated).",
                        "error_code": "INVALID_API_KEY"}
            response = session.get(target, timeout=30)
        response.raise_for_status()
        data = response.json()
    except requests.exceptions.HTTPError as e:
        if e.response is not None and e.response.status_code == 404:
            return {"error": "The Census Bureau has no such dataset or year (HTTP 404)", "error_code": "NOT_FOUND"}
        return _failure(e)
    except requests.exceptions.RequestException as e:
        return _failure(e)
    except ValueError:
        return {"error": "The Census API returned a response that is not JSON", "error_code": "UPSTREAM_DOWN"}
    if not isinstance(data, list) or len(data) < 2:
        return {"error": "The Census Bureau has no rows for this query", "error_code": "NO_DATA"}
    rows = fc.numeric_columns([dict(zip(data[0], row)) for row in data[1:]])
    for row in rows:
        for name, value in row.items():
            if value in _NO_ESTIMATE:
                row[name] = None
    return {"headers": data[0], "data": rows, "count": len(rows)}


# The ACS writes one of these where it has no estimate (too few cases, or not applicable)
_NO_ESTIMATE = {-222222222, -333333333, -555555555, -666666666, -888888888, -999999999}


def _failure(e: Exception) -> Dict[str, Any]:
    message = fc.request_error("The Census API", e, "CENSUS_API_KEY", API_KEY)
    return {"error": message, "error_code": fc.classify_error(message).upper()}


def _vintage(dataset: str, params: Dict, year: str = None) -> Any:
    """A yearly dataset for `year`; without one the newest there is (a year is published 9 to 18 months
    after it ends). The answer says which year it is."""
    result: Dict[str, Any] = {}
    for y in [year] if year else [str(date.today().year - n) for n in range(1, 6)]:
        result = _make_request(f"{y}/{dataset}", dict(params))
        if "error" not in result:
            return {**result, "year": y, "dataset": dataset}
        if result.get("error_code") != "NOT_FOUND":
            break
    return result


def get_acs_data(variables: str = "NAME,B01003_001E", geography: str = "state:*", year: str = None) -> Any:
    return _vintage("acs/acs5", {"get": variables, "for": geography}, year)


def get_trade_data(commodity: str = "0101", country: str = "1220", year: str = None) -> Any:
    """Monthly US imports of a commodity from a country, US dollars: about the last twelve months, or a year."""
    if not commodity.isdigit() or len(commodity) not in (2, 4, 6, 10):
        return {"error": f"{commodity!r} is not a Harmonized System code of 2, 4, 6 or 10 digits", "error_code": "BAD_ARGS"}
    params = {
        "get": "CTY_NAME,I_COMMODITY_SDESC,GEN_VAL_MO,GEN_CIF_MO,VES_WGT_MO,AIR_WGT_MO",
        "COMM_LVL": f"HS{len(commodity)}",
        "I_COMMODITY": commodity,
        "CTY_CODE": country,
        "time": f"from {year}-01 to {year}-12" if year else f"from {fc.ago(months=14, fmt='%Y-%m')}",
    }
    return _make_request("timeseries/intltrade/imports/hs", params)


def get_population(state: str = "*", year: str = None) -> Any:
    """Population of the states from the ACS 1-year estimates, which are controlled to the official population
    estimates. The estimates' own dataset (pep/population) ends with 2021."""
    result = _vintage("acs/acs1", {"get": "NAME,B01003_001E", "for": f"state:{state}"}, year)
    if "error" not in result:
        result["headers"] = ["POP" if h == "B01003_001E" else h for h in result["headers"]]
        result["data"] = [{"POP" if k == "B01003_001E" else k: v for k, v in r.items()} for r in result["data"]]
    return result


def get_housing_data(geography: str = "state:*", year: str = None) -> Any:
    params = {
        "get": "NAME,B25001_001E,B25002_002E,B25002_003E,B25003_002E,B25003_003E",
        "for": geography,
    }
    return _vintage("acs/acs5", params, year)


def get_business_patterns(naics: str = "52", state: str = "*", year: str = None) -> Any:
    """Employees, annual payroll (thousands of dollars) and establishments of an industry by state."""
    params = {
        "get": "NAME,NAICS2017,NAICS2017_LABEL,EMP,PAYANN,ESTAB",
        "for": f"state:{state}",
        "NAICS2017": naics,
    }
    return _vintage("cbp", params, year)


def get_datasets() -> Any:
    """Every dataset of the API with its year, newest first (this list needs no key)."""
    try:
        response = session.get(f"{BASE_URL}.json", timeout=60)
        response.raise_for_status()
        listed = response.json()["dataset"]
    except requests.exceptions.RequestException as e:
        return _failure(e)
    except (ValueError, KeyError):
        return {"error": "The Census API's list of datasets could not be read", "error_code": "UPSTREAM_DOWN"}
    rows = [{"dataset": "/".join(d.get("c_dataset") or []), "title": d.get("title"), "year": d.get("c_vintage")}
            for d in listed]
    rows.sort(key=lambda r: (-(r["year"] or 0), r["dataset"]))
    return {"data": rows, "count": len(rows)}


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

    if command == "acs":
        variables = _arg(args, 1, "NAME,B01003_001E")
        geography = _arg(args, 2, "state:*")
        year = _arg(args, 3)
        result = get_acs_data(variables, geography, year)
    elif command == "trade":
        commodity = _arg(args, 1, "0101")
        country = _arg(args, 2, "1220")
        year = _arg(args, 3)
        result = get_trade_data(commodity, country, year)
    elif command == "population":
        state = _arg(args, 1, "*")
        year = _arg(args, 2)
        result = get_population(state, year)
    elif command == "housing":
        geography = _arg(args, 1, "state:*")
        year = _arg(args, 2)
        result = get_housing_data(geography, year)
    elif command == "business":
        naics = _arg(args, 1, "52")
        state = _arg(args, 2, "*")
        year = _arg(args, 3)
        result = get_business_patterns(naics, state, year)
    elif command == "datasets":
        result = get_datasets()
    print(json.dumps(result))


if __name__ == "__main__":
    main()

"""
HUD (Housing and Urban Development) Data Fetcher
HUD: Fair Market Rents, income limits and housing problems (CHAS) from the HUD User API (free token),
public housing and opportunity zones from HUD's open map layers (no token).

Commands (without a year: the latest one HUD has):
  fmr [year] [state=CA] [county]
  income_limits [year] [state=CA] [county]
  public_housing [state] [city]
  opportunity_zones [state]
  chas [years] [geography_id]
  fmr_history [state=CA] [year_start] [year_end]
"""
import sys
import json
import os
import re
from datetime import datetime, timezone
import requests
from typing import Dict, Any, List

import fincept_connector as fc

API_KEY = os.environ.get('HUD_API_KEY', '')
BASE_URL = "https://www.huduser.gov/hudapi/public"
MAP_URL = "https://services.arcgis.com/VTyQ9soqVukalItT/arcgis/rest/services"

SERVICE = "HUD User"
KEY_ENV = "HUD_API_KEY"

session = fc.http_session()


def _make_request(endpoint: str, params: Dict = None) -> Any:
    # Every HUD User API endpoint answers HTTP 403 without an access token, also one that does not exist.
    if not API_KEY:
        return fc.missing_key(SERVICE, "https://www.huduser.gov/hudapi/public/register", KEY_ENV, "an access token")
    url = f"{BASE_URL}/{endpoint}" if not endpoint.startswith('http') else endpoint
    headers = {"Authorization": f"Bearer {API_KEY}"}
    try:
        response = session.get(url, params=params, headers=headers, timeout=30)
        response.raise_for_status()
        return response.json()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error(SERVICE, e, KEY_ENV, API_KEY)}
    except ValueError:
        return {"error": f"{SERVICE} returned a response that is not JSON"}


def _layer(layer: str, where: str, fields: List[str]) -> Any:
    """The rows of one of HUD's open map layers, all pages."""
    rows: List[Dict] = []
    while True:
        try:
            response = session.get(f"{MAP_URL}/{layer}/query", timeout=60, params={
                "where": where, "outFields": ",".join(fields), "returnGeometry": "false",
                "orderByFields": "OBJECTID", "resultOffset": len(rows), "f": "json"})
            response.raise_for_status()
            body = response.json()
        except requests.exceptions.RequestException as e:
            return {"error": fc.request_error("HUD's map service", e)}
        except ValueError:
            return {"error": "HUD's map service returned a response that is not JSON"}
        if "features" not in body:
            return {"error": f"HUD's map service refused the request: {(body.get('error') or {}).get('message', 'no reason given')}"}
        rows += [f["attributes"] for f in body["features"]]
        if not body.get("exceededTransferLimit") or not body["features"]:
            return rows


def _state(state: str) -> str:
    if not re.fullmatch(r"[A-Za-z]{2}", state or ""):
        raise ValueError(f"{state!r} is not a state: give its two letters, e.g. CA")
    return state.upper()


def _body(answer: Any) -> Any:
    return answer["data"] if isinstance(answer, dict) and isinstance(answer.get("data"), dict) else answer


def get_fair_market_rents(year: str = None, state: str = "CA", county: str = None) -> Any:
    """Fair Market Rents (USD per month by number of bedrooms) of a state's counties and metro areas;
    county = part of its name or its FIPS code."""
    data = _body(_make_request(f"fmr/statedata/{_state(state)}", {"year": year} if year else None))
    if county and isinstance(data, dict) and isinstance(data.get("counties"), list):
        data["counties"] = [r for r in data["counties"]
                            if county.lower() in f"{r.get('county_name')} {r.get('fips_code')}".lower()]
        data.pop("metroareas", None)
        if not data["counties"]:
            return {"error": f"HUD lists no county like {county!r} in {_state(state)}", "error_code": "NO_DATA"}
    return data


def get_income_limits(year: str = None, state: str = "CA", county: str = None) -> Any:
    """Income limits (USD per year by household size); county = its name or its five-digit FIPS code."""
    params = {"year": year} if year else None
    if not county:
        return _body(_make_request(f"il/statedata/{_state(state)}", params))
    if not county.isdigit():
        counties = _make_request(f"fmr/listCounties/{_state(state)}")
        if isinstance(counties, dict) and "error" in counties:
            return counties
        listed = counties if isinstance(counties, list) else counties.get("data") or []
        match = next((c for c in listed if county.lower() in str(c.get("county_name")).lower()), None)
        if not match:
            return {"error": f"HUD lists no county like {county!r} in {_state(state)}", "error_code": "NO_DATA"}
        county = str(match["fips_code"])
    # HUD's id of a whole county is its FIPS code with 99999 in place of a town
    return _body(_make_request(f"il/data/{county if len(county) > 5 else county.zfill(5) + '99999'}", params))


def get_public_housing(state: str = None, city: str = None) -> Any:
    """Public housing developments: size, occupancy, rents and household income as HUD last updated them."""
    names = {"PROJECT_NAME": "project", "FORMAL_PARTICIPANT_NAME": "housing_authority", "STD_CITY": "city",
             "STD_ST": "state", "TOTAL_UNITS": "units", "PCT_OCCUPIED": "occupied_pct",
             "PEOPLE_TOTAL": "people", "RENT_PER_MONTH": "rent_usd_per_month",
             "SPENDING_PER_MONTH": "federal_spending_usd_per_month", "HH_INCOME": "household_income_usd_per_year",
             "MONTHS_WAITING": "months_on_waiting_list", "DEVELOPMENT_CODE": "development_code",
             "LAST_UPDT_DTTM": "updated"}
    where = [f"STD_ST = '{_state(state)}'"] if state else []
    if city:
        where.append("UPPER(STD_CITY) LIKE '{}%'".format(city.upper().replace("'", "''")))
    rows = _layer("Public_Housing_Developments/FeatureServer/0", " AND ".join(where) or "1=1", list(names))
    if isinstance(rows, dict):
        return rows
    data = []
    for r in rows:
        row = {name: r[f].strip() if isinstance(r[f], str) else r[f] for f, name in names.items()}
        # Negative = HUD's codes for "not reported" and "too few households to publish"
        row = {k: None if isinstance(v, (int, float)) and v < 0 else v for k, v in row.items()}
        if row["updated"]:
            row["updated"] = datetime.fromtimestamp(row["updated"] / 1000, timezone.utc).date().isoformat()
        data.append(row)
    return {"data": data, "count": len(data)} if data else {"error": "HUD lists no public housing there", "error_code": "NO_DATA"}


def get_opportunity_zones(state: str = None) -> Any:
    """The census tracts designated as opportunity zones: in 2018 (2010 tracts) and as Zones 2.0 (2020 tracts)."""
    old = _layer("Opportunity_Zones/FeatureServer/13", f"STUSAB = '{_state(state)}'" if state else "1=1",
                 ["GEOID10", "STUSAB", "COUNTY", "Rural"])
    new = old if isinstance(old, dict) else _layer(
        "OpportunityZones2/FeatureServer/0", f"STATE_ABBR = '{_state(state)}'" if state else "1=1",
        ["FIPS", "STATE_ABBR", "County_or_County_Equivalent_Entity", "Rural_QOZ", "POPULATION"])
    if isinstance(new, dict):
        return new
    data = [{"tract": r["GEOID10"], "designation": "2018", "state": r["STUSAB"], "county": r["COUNTY"],
             "rural": r["Rural"] == "Y", "population": None} for r in old]
    data += [{"tract": r["FIPS"], "designation": "2.0", "state": r["STATE_ABBR"],
              "county": (r["County_or_County_Equivalent_Entity"] or "").strip(),
              "rural": r["Rural_QOZ"] == "Rural", "population": r["POPULATION"]} for r in new]
    return {"data": data, "count": len(data)} if data else {"error": "HUD lists no opportunity zone there", "error_code": "NO_DATA"}


def get_chas_data(years: str = None, geography_id: str = None) -> Any:
    """Housing problems by household income: the nation, a state (two-digit FIPS code) or a county (five digits).
    years = the five survey years, e.g. 2017-2021."""
    params: Dict[str, Any] = {"type": 1}
    if geography_id:
        if not re.fullmatch(r"\d{1,2}|\d{5}", geography_id):
            return {"error": f"{geography_id!r} is not a FIPS code: two digits for a state, five for a county", "code": "bad_args"}
        params = {"type": 2, "stateId": int(geography_id)} if len(geography_id) < 5 else \
                 {"type": 3, "stateId": int(geography_id[:2]), "entityId": int(geography_id[2:])}
    if years:
        params["year"] = years
    return _make_request("chas", params)


def get_fmr_history(state: str = "CA", year_start: int = None, year_end: int = None) -> Any:
    # HUD's fiscal year begins in October: the rents of 2027 apply from October 2026
    end = year_end or int(fc.ago(fmt="%Y")) + (int(fc.ago(fmt="%m")) >= 10)
    start = year_start or end - 4
    results = {}
    for year in range(start, end + 1):
        results[str(year)] = get_fair_market_rents(str(year), state)
        if results[str(year)].get("code") == "missing_key":
            return results[str(year)]
    if results and all("error" in r for r in results.values()):
        return next(iter(results.values()))
    return {"state": _state(state), "year_range": f"{start}-{end}", "history": results}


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
    if command == "fmr":
        year = _arg(args, 1)
        state = _arg(args, 2, "CA")
        county = _arg(args, 3)
        result = get_fair_market_rents(year, state, county)
    elif command == "income_limits":
        year = _arg(args, 1)
        state = _arg(args, 2, "CA")
        county = _arg(args, 3)
        result = get_income_limits(year, state, county)
    elif command == "public_housing":
        state = _arg(args, 1)
        city = _arg(args, 2)
        result = get_public_housing(state, city)
    elif command == "opportunity_zones":
        state = _arg(args, 1)
        result = get_opportunity_zones(state)
    elif command == "chas":
        years = _arg(args, 1)
        geography_id = _arg(args, 2)
        result = get_chas_data(years, geography_id)
    elif command == "fmr_history":
        state = _arg(args, 1, "CA")
        year_start = int(_arg(args, 2) or 0)
        year_end = int(_arg(args, 3) or 0)
        result = get_fmr_history(state, year_start, year_end)
    print(json.dumps(result))


if __name__ == "__main__":
    try:
        main()
    except Exception as e:  # bad argument (e.g. a non-numeric limit): still answer in JSON
        print(json.dumps({"error": fc.scrub(str(e) if isinstance(e, ValueError) else f"{type(e).__name__}: {e}", API_KEY)}))

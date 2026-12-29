"""
Gas Infrastructure Data Fetcher
ENTSO-G (European gas grid, keyless): daily physical gas flows - storage withdrawal and injection, LNG
terminals, production, deliveries, and flows between countries point by point. Quantities in GWh per day.

Commands (dates YYYY-MM-DD; without them the last 30 complete gas days):
  storage [country] [start_date] [end_date]
  flows [from_country] [to_country] [start_date] [end_date]
  lng [terminal] [start_date] [end_date]
  production [country] [start_date] [end_date]
  consumption [country] [start_date] [end_date]
  points
"""
import sys
import json
import time
from datetime import datetime, timezone
import requests
from typing import Dict, Any, List

import fincept_connector as fc

BASE_URL = "https://transparency.entsog.eu/api/v1"

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _make_request(endpoint: str, params: Dict = None) -> Any:
    """The rows of one endpoint, or {"error": ...}."""
    url = f"{BASE_URL}/{endpoint}"
    try:
        for wait in (4, 8, None):
            response = session.get(url, params={"limit": -1, **(params or {})}, timeout=60)
            # The service runs a few exports at a time for everybody: 503 "Too many exports are running",
            # or 502 when it gives up on one
            if response.status_code not in (502, 503) or wait is None:
                break
            time.sleep(wait)
        if response.status_code == 404:
            return {"error": "ENTSOG has no data for this country or point and these dates", "error_code": "NO_DATA"}
        if response.status_code in (502, 503):
            return {"error": f"ENTSOG is busy with other downloads (HTTP {response.status_code}) - try again in a minute",
                    "error_code": "UPSTREAM_DOWN"}
        response.raise_for_status()
        body = response.json()
    except requests.exceptions.RequestException as e:
        return {"error": fc.request_error("ENTSOG", e)}
    except ValueError:
        return {"error": "ENTSOG returned a response that is not JSON"}
    rows = next((v for k, v in body.items() if k.lower() == endpoint.lower() and isinstance(v, list)), None)
    return rows if rows else {"error": "ENTSOG has no data for this country or point and these dates", "error_code": "NO_DATA"}


def _flows(endpoint: str, start_date: str, end_date: str, params: Dict) -> Any:
    rows = _make_request(endpoint, {"indicator": "Physical Flow", "periodType": "day", "from": start_date,
                                    "to": end_date, **params})
    if isinstance(rows, dict):
        return rows
    # The gas day still running (06:00 to 06:00 CET) holds only the hours so far
    now = datetime.now(timezone.utc)
    rows = [r for r in rows if r.get("unit") == "kWh/d" and isinstance(fc.number(r.get("value")), (int, float))
            and datetime.fromisoformat(r["periodTo"]) <= now]
    return rows or {"error": "ENTSOG has no complete gas day in these dates yet", "error_code": "NO_DATA"}


def _by_day(country: str, start_date: str, end_date: str, columns: Dict[str, tuple]) -> Any:
    """One row per gas day with the sums over a country's grid operators, GWh. `columns` names the
    neighbour of the grid and the direction each column adds up; None = no operator reports it."""
    rows = _flows("aggregateddata", start_date, end_date,
                  {"countryKey": country.upper(), "adjacentSystemsKey": ",".join(sorted({k for k, _ in columns.values()}))})
    if isinstance(rows, dict):
        return rows
    days: Dict[str, Dict] = {}
    for r in rows:
        value = fc.number(r["value"])
        day = days.setdefault(r["periodFrom"][:10], {c: None for c in columns})
        for name, (system, direction) in columns.items():
            if r.get("adjacentSystemsKey") == system and r.get("directionKey") == direction:
                day[name] = (day[name] or 0.0) + value / 1e6
    data = [{"date": d, **{c: None if v is None else round(v, 3) for c, v in days[d].items()}} for d in sorted(days)]
    return {"country": country.upper(), "unit": "GWh per gas day", "source": "ENTSOG, physical flows as reported by the grid operators",
            "data": data}


def get_storage_data(country: str, start_date: str, end_date: str) -> Any:
    result = _by_day(country, start_date, end_date, {"withdrawal": ("Storage", "entry"), "injection": ("Storage", "exit")})
    for row in result.get("data", []):
        row["net_withdrawal"] = round((row["withdrawal"] or 0.0) - (row["injection"] or 0.0), 3)
    return result


def _point_rows(rows: List[Dict]) -> List[Dict]:
    out = [{"date": r["periodFrom"][:10], "point": r.get("pointLabel"), "point_key": r.get("pointKey"),
            "operator": r.get("operatorLabel"), "direction": r.get("directionKey"),
            "gwh": round(fc.number(r["value"]) / 1e6, 3), "status": r.get("flowStatus")} for r in rows]
    return sorted(out, key=lambda r: (r["date"], str(r["point"]), str(r["operator"])))


def get_interconnection_flows(from_country: str, to_country: str, start_date: str, end_date: str) -> Any:
    """Daily flow into `to_country` at every border point with `from_country`, per grid operator."""
    links = _make_request("interconnections", {"fromCountryKey": from_country.upper(), "toCountryKey": to_country.upper()})
    if isinstance(links, dict):
        return links
    points = sorted({f"{x['toOperatorKey']}{x['toPointKey']}{x['toDirectionKey']}".lower() for x in links
                     if x.get("toOperatorKey") and x.get("toPointKey") and x.get("toDirectionKey")
                     and x.get("fromCountryKey") == from_country.upper() and x.get("toCountryKey") == to_country.upper()})
    if not points:
        return {"error": f"ENTSOG lists no pipeline from {from_country.upper()} to {to_country.upper()}", "error_code": "NO_DATA"}
    rows = _flows("operationaldatas", start_date, end_date, {"pointDirection": ",".join(points)})
    if isinstance(rows, dict):
        return rows
    return {"from": from_country.upper(), "to": to_country.upper(), "unit": "GWh per gas day",
            "note": "One pipeline can appear several times (once per operator, again as a virtual point): do not add the rows up.",
            "data": _point_rows(rows)}


def get_lng_sendout(terminal: str, start_date: str, end_date: str) -> Any:
    """Gas sent into the grid by a country's LNG terminals (country code) or by one of them (point key)."""
    if len(terminal) == 2:
        return _by_day(terminal, start_date, end_date, {"lng_sendout": ("LNG Terminals", "entry")})
    rows = _flows("operationaldatas", start_date, end_date, {"pointKey": terminal, "directionKey": "entry"})
    if isinstance(rows, dict):
        return rows
    return {"terminal": terminal, "unit": "GWh per gas day", "data": _point_rows(rows)}


def get_production(country: str, start_date: str, end_date: str) -> Any:
    return _by_day(country, start_date, end_date, {"production": ("Production", "entry")})


def get_consumption(country: str, start_date: str, end_date: str) -> Any:
    result = _by_day(country, start_date, end_date, {"to_distribution": ("Distribution", "exit"),
                                                     "to_final_consumers": ("Final Consumers", "exit")})
    if "error" not in result:
        result["note"] = ("Deliveries out of the transmission grid. Where a country's operators do not report one of the "
                          "two (Germany: distribution), this is not its whole consumption.")
    return result


def get_points() -> Any:
    rows = _make_request("interconnections")
    return rows if isinstance(rows, dict) else {"interconnections": rows, "count": len(rows)}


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
    if command == "storage":
        country = _arg(args, 1, "DE")
        start_date = _arg(args, 2, fc.ago(days=30))
        end_date = _arg(args, 3, fc.ago(days=1))
        result = get_storage_data(country, start_date, end_date)
    elif command == "flows":
        from_country = _arg(args, 1, "NO")
        to_country = _arg(args, 2, "DE")
        start_date = _arg(args, 3, fc.ago(days=30))
        end_date = _arg(args, 4, fc.ago(days=1))
        result = get_interconnection_flows(from_country, to_country, start_date, end_date)
    elif command == "lng":
        terminal = _arg(args, 1, "DE")
        start_date = _arg(args, 2, fc.ago(days=30))
        end_date = _arg(args, 3, fc.ago(days=1))
        result = get_lng_sendout(terminal, start_date, end_date)
    elif command == "production":
        country = _arg(args, 1, "NL")
        start_date = _arg(args, 2, fc.ago(days=30))
        end_date = _arg(args, 3, fc.ago(days=1))
        result = get_production(country, start_date, end_date)
    elif command == "consumption":
        country = _arg(args, 1, "NL")
        start_date = _arg(args, 2, fc.ago(days=30))
        end_date = _arg(args, 3, fc.ago(days=1))
        result = get_consumption(country, start_date, end_date)
    elif command == "points":
        result = get_points()
    print(json.dumps(result))


if __name__ == "__main__":
    main()

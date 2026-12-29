"""
Statistics Canada Data Fetcher
Statistics Canada: Canadian economic, social, demographic data — GDP, trade, labour, housing.

Series commands (gdp, cpi, unemployment, employment, population, housing) read StatCan's
Web Data Service by vector id (POST getDataFromVectorsAndLatestNPeriods) - no API key
required.

Commands:
  gdp [province=Canada] [frequency=monthly] [start_date] [end_date]
  cpi [product_group=All-items] [province=Canada] [start_date] [end_date]
  labour [province=Canada] [sex] [age] [start_date] [end_date]
  housing [province=Canada] [indicator] [start_date] [end_date]
  unemployment [start_date] [end_date]
  employment [start_date] [end_date]
  population [start_date] [end_date]
  trade [commodity=Total] [partner] [start_date] [end_date]
  dataset [pid=36100104] [start_date] [end_date]
"""
import csv
import io
import sys
import json
import os
import zipfile
import requests
from typing import Dict, Any, Optional, List

import fincept_connector as fc

GDP_TABLE_ID = "36100104"
TRADE_TABLE_ID = 12100011

WDS_BASE = "https://www150.statcan.gc.ca/t1/wds/rest"
WDS_URL = f"{WDS_BASE}/getDataFromVectorsAndLatestNPeriods"

# command -> WDS vector. Latest observations are requested newest-first and returned oldest-first.
# StatCan sends some series in thousands or millions: "scale" is the power of ten of the unit named here.
STATCAN_VECTORS = {
    "gdp": {"vector": 65201210, "label": "Real GDP at basic prices, all industries (chained 2017 $ millions, SAAR)",
            "table": "36-10-0434-01", "unit": "CAD millions", "scale": 6},
    "cpi": {"vector": 41690973, "label": "Consumer Price Index, all-items, Canada (2002=100)",
            "table": "18-10-0004-01", "unit": "index"},
    "unemployment": {"vector": 2062815, "label": "Unemployment rate, 15 years and over, SA",
                     "table": "14-10-0287-01", "unit": "%"},
    "employment": {"vector": 2062817, "label": "Employment rate, 15 years and over, SA",
                   "table": "14-10-0287-01", "unit": "%"},
    "population": {"vector": 466668, "label": "Population estimate, Canada (July 1)",
                   "table": "17-10-0005-01", "unit": "persons"},
    "housing": {"vector": 52300157, "label": "Housing starts, Canada, SAAR",
                "table": "34-10-0158-01", "unit": "units"},
}
DEFAULT_LATEST_N = 600

session = requests.Session()
adapter = requests.adapters.HTTPAdapter(pool_connections=10, pool_maxsize=10, max_retries=3)
session.mount('https://', adapter)
session.mount('http://', adapter)


def _failure(e: Exception) -> Dict[str, Any]:
    message = (fc.request_error("Statistics Canada", e) if isinstance(e, requests.exceptions.RequestException)
               else f"Statistics Canada returned an answer that could not be read: {e}")
    return {"error": message, "code": fc.classify_error(message)}


MAX_TABLE_ROWS = 5000
MAX_TABLE_BYTES = 60_000_000
_TABLE_CODES = {"DGUID", "UOM_ID", "SCALAR_ID", "COORDINATE", "TERMINATED", "DECIMALS"}


def get_dataset(pid: str, start_date: str = None, end_date: str = None) -> Any:
    """Rows of a whole table by its number (36100104 or 36-10-0104-01), newest first; the last two years
    unless a period is given."""
    number = "".join(c for c in str(pid) if c.isdigit())[:8]
    if len(number) != 8:
        return {"error": f"{pid!r} is not a table number: write it like 36-10-0104-01", "code": "bad_args"}
    page = f"https://www150.statcan.gc.ca/t1/tbl1/en/tv.action?pid={number}01"
    if not start_date and not end_date:
        start_date = fc.ago(years=2)
    try:
        answer = session.get(f"{WDS_BASE}/getFullTableDownloadCSV/{number}/en", timeout=30)
        answer.raise_for_status()
        response = session.get(answer.json()["object"], timeout=60, stream=True)
        response.raise_for_status()
        if int(response.headers.get("Content-Length") or 0) > MAX_TABLE_BYTES:
            return {"error": f"This table is too large to load here: open it at {page}", "code": "not_supported"}
        with zipfile.ZipFile(io.BytesIO(response.content)) as archive:
            text = archive.read(f"{number}.csv").decode("utf-8-sig")
    except requests.exceptions.HTTPError as e:
        if e.response is not None and e.response.status_code in (404, 406, 409):
            return {"error": f"Statistics Canada has no table {number}", "code": "no_data"}
        return _failure(e)
    except (requests.exceptions.RequestException, ValueError, KeyError, zipfile.BadZipFile) as e:
        return _failure(e)
    rows, total = [], 0
    for r in csv.DictReader(io.StringIO(text, newline="")):
        day = r.get("REF_DATE") or ""
        if (start_date and day < start_date[:len(day)]) or (end_date and day > end_date[:len(day)]):
            continue
        row = {"date": day, "value": fc.number(r.get("VALUE") or "")}
        row.update({k: v for k, v in r.items() if k and v and k not in _TABLE_CODES and k not in ("REF_DATE", "VALUE")})
        rows.append(row)
    if not rows:
        return {"error": f"Table {number} has no rows in this period", "code": "no_data"}
    rows.sort(key=lambda r: r["date"], reverse=True)
    out = {"success": True, "table": number, "count": min(len(rows), MAX_TABLE_ROWS), "data": rows[:MAX_TABLE_ROWS],
           "source": "Statistics Canada", "url": page}
    if len(rows) > MAX_TABLE_ROWS:
        out["note"] = f"Only the newest {MAX_TABLE_ROWS} of {len(rows)} rows: choose a shorter period"
    return out


def _vector_series(command: str, start_date: str = None, end_date: str = None,
                   latest_n: int = DEFAULT_LATEST_N) -> Any:
    """Fetch one StatCan vector and normalise it to {success, label, unit, count, data:[{date, value}]}."""
    spec = STATCAN_VECTORS[command]
    try:
        response = session.post(WDS_URL, json=[{"vectorId": spec["vector"], "latestN": latest_n}], timeout=30)
        response.raise_for_status()
        payload = response.json()
    except (requests.exceptions.RequestException, ValueError) as e:
        return _failure(e)

    item = payload[0] if isinstance(payload, list) and payload else {}
    if item.get("status") != "SUCCESS" or "object" not in item:
        return {"error": f"StatCan returned no data for vector v{spec['vector']}: {item.get('object') or item}"}

    rows = []
    for point in item["object"].get("vectorDataPoint", []):
        ref = str(point.get("refPer", ""))
        if start_date and ref < start_date:
            continue
        if end_date and ref > end_date:
            continue
        try:
            value = float(point.get("value"))
        except (TypeError, ValueError):
            continue  # suppressed / missing observation - a gap stays a gap
        power = int(point.get("scalarFactorCode") or 0) - spec.get("scale", 0)
        if power:
            value = round(value * 10.0 ** power, 6)
        # Monthly reference periods are the 1st of the month; show them as YYYY-MM. The population estimate
        # is for 1 July of the year StatCan names by its first day.
        rows.append({"date": f"{ref[:4]}-07-01" if command == "population" else ref[:7], "value": value})
    rows.sort(key=lambda r: r["date"])

    return {
        "success": True,
        "series": command,
        "vector_id": f"v{spec['vector']}",
        "label": spec["label"],
        "unit": spec["unit"],
        "frequency": "Annual" if command == "population" else "Monthly",
        "table": spec["table"],
        "count": len(rows),
        "data": rows,
        "source": "Statistics Canada",
    }


def _only(command: str, *asked) -> Optional[Dict[str, Any]]:
    """An error when a breakdown was asked for that the command's one series does not have."""
    for value, available in asked:
        if value.strip().lower() != available.lower():
            table = STATCAN_VECTORS[command]["table"]
            return {"error": f"This command has {available!r} only, not {value!r}: use the dataset command with "
                             f"table {table} for other breakdowns", "code": "not_supported"}
    return None


def get_gdp(province: str = "Canada", frequency: str = "monthly", start_date: str = None, end_date: str = None) -> Any:
    return _only("gdp", (province, "Canada"), (frequency, "monthly")) or _vector_series("gdp", start_date, end_date)


def get_cpi(product_group: str = "All-items", province: str = "Canada", start_date: str = None, end_date: str = None) -> Any:
    return _only("cpi", (product_group, "All-items"), (province, "Canada")) or _vector_series("cpi", start_date, end_date)


def get_labour_force(province: str = "Canada", sex: str = "Both sexes", age: str = "15 years and over", start_date: str = None, end_date: str = None) -> Any:
    return _only("unemployment", (province, "Canada"), (sex, "Both sexes"), (age, "15 years and over")) \
        or _vector_series("unemployment", start_date, end_date)


def get_housing(province: str = "Canada", indicator: str = "Housing starts", start_date: str = None, end_date: str = None) -> Any:
    return _only("housing", (province, "Canada"), (indicator, "Housing starts")) \
        or _vector_series("housing", start_date, end_date)


# Table 12-10-0011-01: geography, flow, basis (2 = balance of payments), 2 = seasonally adjusted, partner
_TRADE_FLOWS = {"imports": 1, "exports": 2, "balance": 3}


def get_trade(commodity: str = "Total", partner: str = "All countries", start_date: str = None, end_date: str = None) -> Any:
    """Monthly merchandise trade with a partner: exports, imports and balance, CAD millions, SA."""
    if commodity.strip().lower() != "total":
        return {"error": "This table has total merchandise trade only: leave the commodity at Total",
                "code": "not_supported"}
    try:
        answer = session.post(f"{WDS_BASE}/getCubeMetadata", json=[{"productId": TRADE_TABLE_ID}], timeout=30)
        answer.raise_for_status()
        dimension = next(d for d in answer.json()[0]["object"]["dimension"] if "partner" in d["dimensionNameEn"].lower())
        partners = {m["memberNameEn"].lower(): m for m in dimension["member"]}
        member = partners.get(partner.strip().lower())
        if member is None:
            names = ", ".join(m["memberNameEn"] for m in dimension["member"])
            return {"error": f"No trade figures for {partner!r}. Choose one of: {names}", "code": "bad_args"}
        wanted = [{"productId": TRADE_TABLE_ID, "latestN": DEFAULT_LATEST_N,
                   "coordinate": f"1.{flow}.2.2.{member['memberId']}.0.0.0.0.0"} for flow in _TRADE_FLOWS.values()]
        answer = session.post(f"{WDS_BASE}/getDataFromCubePidCoordAndLatestNPeriods", json=wanted, timeout=30)
        answer.raise_for_status()
        by_flow = {int(o["object"]["coordinate"].split(".")[1]): o["object"]["vectorDataPoint"]
                   for o in answer.json() if o.get("status") == "SUCCESS"}
    except (requests.exceptions.RequestException, ValueError, KeyError, IndexError, StopIteration) as e:
        return _failure(e)
    if len(by_flow) < len(_TRADE_FLOWS):
        return {"error": f"Statistics Canada has no trade figures for {partner}", "code": "no_data"}
    months: Dict[str, Dict] = {}
    for name, flow in _TRADE_FLOWS.items():
        for point in by_flow[flow]:
            day = str(point.get("refPer", ""))
            if point.get("value") is None or (start_date and day < start_date) or (end_date and day > end_date):
                continue
            power = int(point.get("scalarFactorCode") or 0) - 6
            months.setdefault(day[:7], {"date": day[:7]})[name] = round(float(point["value"]) * 10.0 ** power, 3)
    rows = [months[m] for m in sorted(months)]
    if not rows:
        return {"error": "No trade figures in this period", "code": "no_data"}
    return {"success": True, "series": "trade", "partner": member["memberNameEn"],
            "label": f"Merchandise trade with {member['memberNameEn']}, balance of payments basis, SA",
            "unit": "CAD millions", "table": "12-10-0011-01", "count": len(rows), "data": rows,
            "source": "Statistics Canada"}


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
    if command == "dataset":
        pid = _arg(args, 1, GDP_TABLE_ID)
        start_date = _arg(args, 2)
        end_date = _arg(args, 3)
        result = get_dataset(pid, start_date, end_date)
    elif command == "gdp":
        province = _arg(args, 1, "Canada")
        frequency = _arg(args, 2, "monthly")
        start_date = _arg(args, 3)
        end_date = _arg(args, 4)
        result = get_gdp(province, frequency, start_date, end_date)
    elif command == "cpi":
        product_group = _arg(args, 1, "All-items")
        province = _arg(args, 2, "Canada")
        start_date = _arg(args, 3)
        end_date = _arg(args, 4)
        result = get_cpi(product_group, province, start_date, end_date)
    elif command == "labour":
        province = _arg(args, 1, "Canada")
        sex = _arg(args, 2, "Both sexes")
        age = _arg(args, 3, "15 years and over")
        start_date = _arg(args, 4)
        end_date = _arg(args, 5)
        result = get_labour_force(province, sex, age, start_date, end_date)
    elif command == "housing":
        province = _arg(args, 1, "Canada")
        indicator = _arg(args, 2, "Housing starts")
        start_date = _arg(args, 3)
        end_date = _arg(args, 4)
        result = get_housing(province, indicator, start_date, end_date)
    elif command in ("unemployment", "employment", "population"):
        # <command> [start_date] [end_date]  (YYYY-MM-DD)
        start_date = _arg(args, 1)
        end_date = _arg(args, 2)
        result = _vector_series(command, start_date, end_date)
    elif command == "trade":
        commodity = _arg(args, 1, "Total")
        partner = _arg(args, 2, "All countries")
        start_date = _arg(args, 3)
        end_date = _arg(args, 4)
        result = get_trade(commodity, partner, start_date, end_date)
    print(json.dumps(result))


if __name__ == "__main__":
    main()

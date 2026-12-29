"""Requests to the EIA open-data API, version 2, shared by the eia_*_data.py connectors.
Not a connector itself.

Two rules of that API are easy to miss: a request that names no data column gets dates and names but
no numbers, and a route takes only its own filters ("facets"), as codes. The series ids the connectors
use are the ones of EIA's bulk catalogue (https://www.eia.gov/opendata/bulk/manifest.txt).
"""
import re
from calendar import monthrange
from datetime import date, timedelta
from typing import Any, Dict, Optional, Sequence

import requests

import fincept_connector as fc

BASE_URL = "https://api.eia.gov/v2"
SERVICE = "EIA"
PAGE_ROWS = 5000  # the most rows EIA puts in one answer
MAX_PAGES = 10

# What a request without any date asks for: a period that ends today.
DEFAULT_SPAN = {
    "hourly": {"days": 2},
    "daily": {"years": 1},
    "weekly": {"years": 1},
    "monthly": {"months": 24},
    "quarterly": {"years": 5},
    "annual": {"years": 10},
}
# The last part of an id in EIA's earlier form (PET.WCRSTUS1.W) is its frequency.
SERIES_FREQUENCY = {"A": "annual", "Q": "quarterly", "M": "monthly", "W": "weekly", "4": "weekly", "D": "daily",
                    "H": "hourly"}

session = fc.http_session()


def period(text: str, frequency: str, last: bool = False) -> str:
    """A year, quarter, month or date in the form `frequency` needs. A longer period than that becomes
    its first part, or its last one with `last`. ValueError when `text` is none of these."""
    m = re.fullmatch(r"(\d{4})(?:-?Q([1-4])|-(\d{2})(?:-(\d{2})(?:[T ](\d{2}).*)?)?)?", str(text).strip().upper())
    if not m:
        raise ValueError(f"{text!r} is not a date: write it as YYYY-MM-DD")
    year = int(m[1])
    month = int(m[3]) if m[3] else int(m[2]) * 3 - (0 if last else 2) if m[2] else 12 if last else 1
    if not 1 <= month <= 12:
        raise ValueError(f"{text!r} is not a date: there is no month {month}")
    days = monthrange(year, month)[1]
    day = int(m[4]) if m[4] else days if last else 1
    if not 1 <= day <= days:
        raise ValueError(f"{text!r} is not a date: that month has {days} days")
    if frequency == "annual":
        return f"{year}"
    if frequency == "quarterly":
        return f"{year}-Q{(month + 2) // 3}"
    if frequency == "monthly":
        return f"{year}-{month:02d}"
    if frequency == "hourly":
        return f"{year}-{month:02d}-{day:02d}T{m[5] or ('23' if last else '00')}"
    return f"{year}-{month:02d}-{day:02d}"


def span(start: Optional[str], end: Optional[str], frequency: str) -> tuple:
    """(start, end) for `frequency`; without either, the default period up to today."""
    if not start and not end:
        start = fc.ago(**DEFAULT_SPAN[frequency])
    return period(start, frequency) if start else None, period(end, frequency, last=True) if end else None


def _failure(message: str) -> Dict[str, Any]:
    code = fc.classify_error(message)
    return {"error": message, "code": code, **({"env_key": "EIA_API_KEY"} if code == "auth_failed" else {})}


def get(key: str, route: str, params: Optional[Dict] = None) -> Dict[str, Any]:
    """The JSON answer of one route, or {"error": ...}."""
    # Every route answers HTTP 403 without a key: say so before any network call.
    if not key:
        return fc.missing_key("The EIA Open Data API", "https://www.eia.gov/opendata/register.php",
                              "EIA_API_KEY", what="a free API key")
    try:
        response = session.get(f"{BASE_URL}/{route}", params={**(params or {}), "api_key": key}, timeout=30)
        response.raise_for_status()
        answer = response.json()
    except requests.exceptions.RequestException as e:
        return _failure(fc.request_error(SERVICE, e, "EIA_API_KEY", key))
    except ValueError:
        return _failure(f"{SERVICE} returned a response that is not JSON")
    if not isinstance(answer, dict) or not isinstance(answer.get("response"), dict):
        return {"error": f"{SERVICE} returned an answer without data", "code": "upstream_down"}
    answer.pop("request", None)  # it repeats the caller's key
    return answer


def _with_numbers(rows: list, columns: Sequence[str]) -> list:
    """EIA writes its numbers as text."""
    for row in rows:
        for name in columns:
            if name in row:
                row[name] = fc.number(row[name])
    return rows


def rows(key: str, route: str, frequency: str, facets: Optional[Dict[str, Any]] = None, start: Optional[str] = None,
         end: Optional[str] = None, columns: Sequence[str] = ("value",)) -> Dict[str, Any]:
    """{"response": {"frequency", "total", "data": [rows, newest first]}} of a route, or {"error": ...}.
    `facets` maps a filter to one code or a list of codes."""
    try:
        start, end = span(start, end, frequency)
    except ValueError as e:
        return {"error": str(e), "code": "bad_args"}
    params: Dict[str, Any] = {"frequency": frequency, "sort[0][column]": "period", "sort[0][direction]": "desc",
                              "length": PAGE_ROWS}
    params.update({f"data[{i}]": name for i, name in enumerate(columns)})
    params.update({f"facets[{name}][]": codes for name, codes in (facets or {}).items()})
    params.update({k: v for k, v in (("start", start), ("end", end)) if v})
    found: list = []
    total = 0
    for page in range(MAX_PAGES):
        answer = get(key, f"{route}/data/", {**params, "offset": page * PAGE_ROWS})
        if "error" in answer:
            return answer
        part = answer["response"].get("data") or []
        total = int(answer["response"].get("total") or 0)
        found += part
        if len(part) < PAGE_ROWS:
            break
    if not found:
        return {"error": "EIA has no data for these inputs and this period", "code": "no_data"}
    out: Dict[str, Any] = {"response": {"frequency": frequency, "total": len(found),
                                        "data": _with_numbers(found, columns)}}
    if total > len(found):
        out["note"] = f"Only the newest {len(found)} of {total} rows were read: choose a shorter period"
    return out


def series(key: str, series_id: str, start: Optional[str] = None, end: Optional[str] = None) -> Dict[str, Any]:
    """One series by its id in EIA's earlier form, such as PET.WCRSTUS1.W (newest first)."""
    frequency = SERIES_FREQUENCY.get(series_id.rsplit(".", 1)[-1].upper())
    if series_id.count(".") < 2 or not frequency:
        return {"error": f"{series_id} is not a full series id: write it as PET.WCRSTUS1.W (the last part is the "
                         f"frequency: {', '.join(SERIES_FREQUENCY)})", "code": "bad_args"}
    try:
        start, end = span(start, end, frequency)
    except ValueError as e:
        return {"error": str(e), "code": "bad_args"}
    answer = get(key, f"seriesid/{series_id}")
    if "error" in answer:
        return answer
    found = [r for r in answer["response"].get("data") or []
             if (not start or str(r.get("period", "")) >= start) and (not end or str(r.get("period", "")) <= end)]
    if not found:
        return {"error": f"EIA has no data for {series_id} in this period", "code": "no_data"}
    found.sort(key=lambda r: str(r.get("period", "")), reverse=True)
    answer["response"].update({"data": _with_numbers(found, ("value",)), "total": len(found)})
    return answer


def pick(table: Dict[str, Any], text: str, what: str) -> Any:
    """The entry of `table` a person means by `text` (case, spaces and dots do not matter).
    ValueError with the choices when there is none."""
    def plain(s: str) -> str:
        return re.sub(r"[^a-z0-9]", "", str(s).lower())

    found = {plain(name): value for name, value in table.items()}.get(plain(text))
    if found is None:
        raise ValueError(f"Unknown {what} {text!r}. Choose one of: {', '.join(table)}")
    return found


def steo_first_forecast(today: Optional[date] = None) -> str:
    """YYYY-MM of the first forecast month in the current Short-Term Energy Outlook.

    That is the month of the release: the Tuesday after the month's first Thursday, one day later after
    a Monday holiday and one week later when that Thursday is New Year's Day (the EIA release schedule).
    Until the release is out, the data are those of the month before."""
    today = today or date.today()
    first = today.replace(day=1)
    thursday = first + timedelta(days=(3 - first.weekday()) % 7)
    if (thursday.month, thursday.day) == (1, 1):
        thursday += timedelta(days=7)
    if today > thursday + timedelta(days=6):
        return today.strftime("%Y-%m")
    return (first - timedelta(days=1)).strftime("%Y-%m")


def steo(key: str, series_ids: Any, frequency: str = "monthly", start: Optional[str] = None,
         end: Optional[str] = None) -> Dict[str, Any]:
    """Rows of the Short-Term Energy Outlook, each with "forecast" true or false: the answer itself does
    not say which months are projections. "first_forecast" is the first such month."""
    answer = rows(key, "steo", frequency, {"seriesId": series_ids}, start, end)
    if "error" not in answer:
        first = steo_first_forecast()
        for row in answer["response"]["data"]:
            row["forecast"] = period(row["period"], "monthly", last=True) >= first
        answer["first_forecast"] = first
    return answer

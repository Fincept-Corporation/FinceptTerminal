"""
National Bank of Romania (BNR) Data Wrapper
Fetches data from the BNR public XML API.

API Reference:
  Base URL:  https://curs.bnr.ro  (www.bnr.ro/nbrfxrates.xml now answers 404 and redirects to the
             HTML home page - checked 2026-11-16)
  Format:    XML (utf-8); namespace http://www.bnr.ro/xsd in older files, https://www.bnr.ro/xsd in newer
  Auth:      None required — fully public
  Docs:      https://www.bnr.ro/Cursuri-de-schimb-524.aspx

Endpoints:
  GET /nbrfxrates.xml                    — Latest reference rates (today)
  GET /files/xml/years/nbrfxrates{Y}.xml — All rates for a calendar year
  (/nbrfxrates.xml?date=YYYYMMDD ignores the date and returns today's rates, so a specific date is
   looked up in the year file.)

Exchange rates expressed as RON per foreign currency unit.
Some currencies use a multiplier (e.g. JPY per 100, HUF per 100, KRW per 100).

Currencies published (36+):
  AED, AUD, BGN, BRL, CAD, CHF, CNY, CZK, DKK, EGP, EUR, GBP, HKD,
  HUF, IDR, ILS, INR, ISK, JPY, KRW, MDL, MXN, MYR, NOK, NZD, PHP,
  PLN, RON (1), RSD, RUB, SEK, SGD, THB, TRY, UAH, USD, XAU, XDR, ZAR

Returns JSON output for C++ integration.
"""

import sys
import json
import requests
import traceback
import xml.etree.ElementTree as ET
from typing import Dict, Any, List, Optional
from datetime import datetime, date, timedelta, timezone

import fincept_connector as fc
import fincept_json


BASE_URL        = "https://curs.bnr.ro"
DEFAULT_TIMEOUT = (10, 30)


def _local(tag: str) -> str:
    """Element name without its namespace (the feed's namespace URI changed from http:// to https://)."""
    return tag.rsplit("}", 1)[-1]


def _error_text(e: Exception) -> str:
    if isinstance(e, requests.exceptions.RequestException):
        return fc.request_error("National Bank of Romania", e)
    if isinstance(e, ET.ParseError):
        return f"BNR returned malformed XML: {e}"
    return str(e)

MAJOR_CURRENCIES = ["USD", "EUR", "GBP", "JPY", "CHF", "CAD", "AUD",
                    "NOK", "SEK", "DKK", "CNY", "PLN", "HUF", "CZK"]


def _year_start() -> date:
    """1 January of this year; of last year in the first days of a year, which has no rates yet."""
    today = date.today()
    return date(today.year - (today.month == 1 and today.day <= 10), 1, 1)


# ---------------------------------------------------------------------------
# Error container
# ---------------------------------------------------------------------------

def _per_currency(rates, date=""):
    """{CODE: rate, "date": ...} -> [{date, currency, rate}]: a snapshot as a row per currency."""
    rates = rates or {}
    d = rates.get("date", date) or date
    return [{"date": d, "currency": k, "rate": v} for k, v in rates.items() if k != "date"]


class BNRError:
    def __init__(self, endpoint: str, error: str, status_code: Optional[int] = None):
        self.endpoint    = endpoint
        self.error       = error
        self.status_code = status_code
        self.timestamp   = int(datetime.now(timezone.utc).timestamp())

    def to_dict(self) -> Dict[str, Any]:
        return {
            "success":     False,
            "endpoint":    self.endpoint,
            "error":       self.error,
            "status_code": self.status_code,
            "timestamp":   self.timestamp,
            "type":        "BNRError",
        }


# ---------------------------------------------------------------------------
# Main wrapper
# ---------------------------------------------------------------------------

class BNRWrapper:
    """
    Wrapper for the National Bank of Romania XML data feed.

    All rates are RON per 1 unit of foreign currency.
    For currencies with multiplier > 1 (e.g. JPY, HUF, KRW, IDR, ISK):
      actual_rate = obs_value / multiplier
    The wrapper normalises all rates to RON per 1 unit.
    """

    def __init__(self):
        self.session = fc.http_session()
        self.session.headers.update({
            "User-Agent": "Fincept-Terminal/4.0.2",
            "Accept":     "application/xml, text/xml, */*",
        })

    # ------------------------------------------------------------------
    # Internal helpers
    # ------------------------------------------------------------------

    def _fetch_xml(self, url: str) -> bytes:
        resp = self.session.get(url, timeout=DEFAULT_TIMEOUT)
        resp.raise_for_status()
        # bnr.ro redirects automated clients from the XML feeds to its HTML home page; feeding that
        # to the XML parser surfaced as the cryptic "syntax error: line 1, column 0".
        head = resp.content[:200].lstrip().lower()
        if not (head.startswith(b"<?xml") or head.startswith(b"<dataset")):
            raise ValueError("BNR returned its HTML website instead of the XML rates feed "
                             "(request redirected - bot protection or site maintenance); try again later")
        return resp.content

    def _parse_dataset(self, content: bytes) -> List[Dict[str, Any]]:
        """
        Parse a BNR XML DataSet (single date or full-year).
        Returns list of {date, CCY1: rate, CCY2: rate, ...} rows.
        RON rates are normalised: value / multiplier.
        """
        root = ET.fromstring(content)
        rows: List[Dict[str, Any]] = []

        for cube in (el for el in root.iter() if _local(el.tag) == "Cube"):
            d = cube.get("date", "")
            row: Dict[str, Any] = {"date": d}
            for rate_el in (el for el in cube if _local(el.tag) == "Rate"):
                ccy  = rate_el.get("currency", "")
                mult = int(rate_el.get("multiplier", "1"))
                try:
                    row[ccy] = round(float(rate_el.text) / mult, 6)
                except (ValueError, TypeError):
                    pass  # no rate that day
            if d:
                rows.append(row)

        return sorted(rows, key=lambda r: r["date"])

    def _parse_header(self, content: bytes) -> Dict[str, str]:
        """Extract header metadata (publisher, publish date, message type)."""
        root = ET.fromstring(content)
        text = {_local(el.tag): (el.text or "").strip() for el in root.iter()}
        if "Header" not in text:
            return {}
        return {
            "publisher":      text.get("Publisher", ""),
            "publish_date":   text.get("PublishingDate", ""),
            "orig_currency":  text.get("OrigCurrency") or "RON",
        }

    def _today_url(self) -> str:
        return f"{BASE_URL}/nbrfxrates.xml"

    def _year_url(self, year: int) -> str:
        return f"{BASE_URL}/files/xml/years/nbrfxrates{year}.xml"

    def _rows_between(self, start: date, end: date) -> List[Dict[str, Any]]:
        """Rates published from `start` to `end`. The file of a new year appears with its first rates."""
        rows: List[Dict[str, Any]] = []
        for y in range(start.year, end.year + 1):
            try:
                rows += self._parse_dataset(self._fetch_xml(self._year_url(y)))
            except (requests.exceptions.RequestException, ValueError):
                if y == start.year or y != _year_start().year + 1:
                    raise
        return [r for r in rows if start.isoformat() <= r["date"] <= end.isoformat()]

    # ------------------------------------------------------------------
    # Public methods
    # ------------------------------------------------------------------

    def get_today(self) -> Dict[str, Any]:
        """Latest reference rates (today's publication)."""
        url = self._today_url()
        try:
            content = self._fetch_xml(url)
            rows    = self._parse_dataset(content)
            latest  = rows[-1] if rows else {}
            return {
                "success":   True,
                "date":      latest.get("date", ""),
                "data":      _per_currency(latest),
                "rates":     {k: v for k, v in latest.items() if k != "date"},
                "note":      "RON per 1 unit of foreign currency (normalised for multiplied currencies)",
                "source":    "National Bank of Romania",
                "url":       url,
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.HTTPError as e:
            sc = e.response.status_code if e.response is not None else None
            return BNRError("today", _error_text(e), sc).to_dict()
        except Exception as e:
            return BNRError("today", _error_text(e)).to_dict()

    def get_date(self, rate_date: str) -> Dict[str, Any]:
        """Reference rates for a specific date (YYYY-MM-DD); on a day without a fixing (weekend, holiday)
        the latest earlier publication of that year is returned."""
        try:
            wanted = datetime.strptime(rate_date, "%Y-%m-%d").date().isoformat()
            url = self._year_url(int(wanted[:4]))
            content = self._fetch_xml(url)
            rows    = [r for r in self._parse_dataset(content) if r["date"] <= wanted]
            if not rows:
                return BNRError(f"date/{rate_date}", f"No BNR reference rates published on or before {wanted} "
                                                     f"in {wanted[:4]}").to_dict()
            entry   = rows[-1]
            return {
                "success":   True,
                "date":      entry.get("date", rate_date),
                "requested_date": wanted,
                "data":      entry,
                "note":      "RON per 1 unit of foreign currency",
                "source":    "National Bank of Romania",
                "url":       url,
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.HTTPError as e:
            sc = e.response.status_code if e.response is not None else None
            return BNRError(f"date/{rate_date}", _error_text(e), sc).to_dict()
        except Exception as e:
            return BNRError(f"date/{rate_date}", _error_text(e)).to_dict()

    def get_year(self, year: Optional[int] = None) -> Dict[str, Any]:
        """All reference rates for a calendar year (this year's when none is given)."""
        start = date(year, 1, 1) if year else _year_start()
        end   = date(year, 12, 31) if year else date.today()
        year  = end.year
        url = self._year_url(year)
        try:
            rows = self._rows_between(start, end)
            return {
                "success":   True,
                "year":      int(rows[-1]["date"][:4]) if rows else year,
                "data":      rows,
                "count":     len(rows),
                "note":      "RON per 1 unit of foreign currency",
                "source":    "National Bank of Romania",
                "url":       url,
                "timestamp": int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.HTTPError as e:
            sc = e.response.status_code if e.response is not None else None
            return BNRError(f"year/{year}", _error_text(e), sc).to_dict()
        except Exception as e:
            return BNRError(f"year/{year}", _error_text(e)).to_dict()

    def get_range(self, start_date: str, end_date: Optional[str] = None) -> Dict[str, Any]:
        """
        Reference rates for a date range.
        Fetches the relevant year file(s) and filters to the requested window.
        """
        try:
            start = datetime.strptime(start_date, "%Y-%m-%d").date()
            end   = datetime.strptime(end_date, "%Y-%m-%d").date() if end_date else date.today()
            filtered = self._rows_between(start, end)
            return {
                "success":    True,
                "start_date": start_date,
                "end_date":   end.isoformat(),
                "data":       filtered,
                "count":      len(filtered),
                "note":       "RON per 1 unit of foreign currency",
                "source":     "National Bank of Romania",
                "timestamp":  int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.HTTPError as e:
            sc = e.response.status_code if e.response is not None else None
            return BNRError("range", _error_text(e), sc).to_dict()
        except Exception as e:
            return BNRError("range", _error_text(e)).to_dict()

    def get_currency(self, currency: str,
                     start_date: Optional[str] = None,
                     end_date: Optional[str] = None) -> Dict[str, Any]:
        """
        Historical rates for a single currency vs RON.
        Defaults to current year if no dates given.
        """
        try:
            currency = currency.upper()
            start = datetime.strptime(start_date, "%Y-%m-%d").date() if start_date else _year_start()
            endd  = datetime.strptime(end_date, "%Y-%m-%d").date() if end_date else date.today()
            start_date, end = start.isoformat(), endd.isoformat()
            rows     = self._rows_between(start, endd)
            all_rows = [{"date": r["date"], currency: r[currency]} for r in rows if currency in r]
            if not all_rows:
                known = sorted({c for r in rows for c in r} - {"date"})
                if known:
                    return {**BNRError(f"currency/{currency}", f"The National Bank of Romania has no rate for {currency} "
                                                               f"from {start_date} to {end}. It has: {', '.join(known)}"
                                       ).to_dict(), "code": "bad_args"}
                return {**BNRError(f"currency/{currency}", f"The National Bank of Romania published no rates from "
                                                           f"{start_date} to {end}").to_dict(), "code": "no_data"}
            return {
                "success":    True,
                "currency":   currency,
                "start_date": start_date,
                "end_date":   end,
                "data":       all_rows,
                "count":      len(all_rows),
                "note":       f"RON per 1 {currency}",
                "source":     "National Bank of Romania",
                "timestamp":  int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.HTTPError as e:
            sc = e.response.status_code if e.response is not None else None
            return BNRError(f"currency/{currency}", _error_text(e), sc).to_dict()
        except Exception as e:
            return BNRError(f"currency/{currency}", _error_text(e)).to_dict()

    def get_major_currencies(self, start_date: Optional[str] = None) -> Dict[str, Any]:
        """Major currencies vs RON for current year (or from start_date)."""
        try:
            start = datetime.strptime(start_date, "%Y-%m-%d").date() if start_date else _year_start()
            start_date = start.isoformat()
            filtered = []
            for r in self._rows_between(start, date.today()):
                entry = {"date": r["date"]}
                for c in MAJOR_CURRENCIES:
                    if c in r:
                        entry[c] = r[c]
                filtered.append(entry)
            return {
                "success":    True,
                "currencies": MAJOR_CURRENCIES,
                "start_date": start_date,
                "data":       filtered,
                "count":      len(filtered),
                "note":       "RON per 1 unit of foreign currency",
                "source":     "National Bank of Romania",
                "timestamp":  int(datetime.now(timezone.utc).timestamp()),
            }
        except requests.exceptions.HTTPError as e:
            sc = e.response.status_code if e.response is not None else None
            return BNRError("major_currencies", _error_text(e), sc).to_dict()
        except Exception as e:
            return BNRError("major_currencies", _error_text(e)).to_dict()

    def get_overview(self) -> Dict[str, Any]:
        """Snapshot: today's rates for major currencies."""
        today = self.get_today()
        if not today.get("success"):
            return today
        data = today.get("rates", {})
        snapshot = {c: data[c] for c in MAJOR_CURRENCIES if c in data}
        return {
            "success":   True,
            "date":      today.get("date"),
            "data":      _per_currency(snapshot, today.get("date", "")),
            "rates":     snapshot,
            "full_data": data,
            "note":      "RON per 1 unit of foreign currency",
            "source":    "National Bank of Romania",
            "timestamp": int(datetime.now(timezone.utc).timestamp()),
        }

    def available_currencies(self) -> Dict[str, Any]:
        """List currencies available in BNR data."""
        return {
            "success": True,
            "major_currencies": MAJOR_CURRENCIES,
            "all_currencies": [
                "AED", "AUD", "BRL", "CAD", "CHF", "CNY", "CZK", "DKK",
                "EGP", "EUR", "GBP", "HKD", "HUF", "IDR", "ILS", "INR",
                "ISK", "JPY", "KRW", "MDL", "MXN", "MYR", "NOK", "NZD",
                "PHP", "PLN", "RSD", "RUB", "SEK", "SGD", "THB", "TRY",
                "UAH", "USD", "XAU", "XDR", "ZAR",
            ],
            "note":      "Rates expressed as RON per 1 unit; multiplied currencies (JPY, HUF, KRW, IDR, ISK) are normalised",
            "source":    "National Bank of Romania",
            "timestamp": int(datetime.now(timezone.utc).timestamp()),
        }


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

COMMANDS = {
    "today":    "                              — Today's reference rates (all currencies)",
    "date":     "<YYYY-MM-DD>                 — Rates for a specific date",
    "year":     "[year]                        — All rates for a calendar year",
    "range":    "<start YYYY-MM-DD> [end]      — Rates for a date range",
    "currency": "<CCY> [start] [end]           — Single currency vs RON history",
    "major":    "[start YYYY-MM-DD]            — Major currencies this year",
    "overview": "                              — Today's major currency snapshot",
    "available":"                              — List available currencies",
}


def _a(n: int, d: Any = None) -> Any:
    return sys.argv[n] if len(sys.argv) > n and sys.argv[n] else d


def main() -> None:
    if len(sys.argv) < 2:
        print(fincept_json.dumps({
            "error":    "No command provided.",
            "usage":    "python bnr_data.py <command> [args...]",
            "commands": COMMANDS,
        }))
        sys.exit(1)

    cmd     = sys.argv[1].lower()
    wrapper = BNRWrapper()

    try:
        if cmd == "today":
            result = wrapper.get_today()
        elif cmd == "date":
            if len(sys.argv) < 3:
                result = {"error": "date requires <YYYY-MM-DD>"}
            else:
                result = wrapper.get_date(sys.argv[2])
        elif cmd == "year":
            result = wrapper.get_year(int(_a(2) or 0))
        elif cmd == "range":
            if len(sys.argv) < 3:
                result = {"error": "range requires <start_date>"}
            else:
                result = wrapper.get_range(sys.argv[2], _a(3))
        elif cmd == "currency":
            if len(sys.argv) < 3:
                result = {"error": "currency requires <CCY>"}
            else:
                result = wrapper.get_currency(sys.argv[2], _a(3), _a(4))
        elif cmd == "major":
            result = wrapper.get_major_currencies(_a(2))
        elif cmd == "overview":
            result = wrapper.get_overview()
        elif cmd in ("available", "currencies"):
            result = wrapper.available_currencies()
        else:
            result = {"error": f"Unknown command: {cmd}", "commands": COMMANDS}

        print(fincept_json.dumps(result))

    except Exception as exc:
        print(fincept_json.dumps({
            "success":   False,
            "error":     _error_text(exc),
            "traceback": traceback.format_exc(),
        }))
        sys.exit(1)


if __name__ == "__main__":
    main()

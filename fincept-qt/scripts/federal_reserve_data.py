"""
Federal Reserve Data Fetcher
Modular, fault-tolerant wrapper for Federal Reserve Economic Data
Based on OpenBB Federal Reserve provider with comprehensive endpoints
Each endpoint works independently with isolated error handling

Sources: NY Fed Markets API (EFFR, SOFR, OBFR, SOMA), Treasury.gov (par yield curve), and the XML files
of the Fed's H.15 and H.6 releases. The Fed closes its Data Download Program in 2027 (prepared packages
on 31 March, the whole tool on 1 July); the release files stay.
"""

import sys
import csv
import io
import json
import math
import zipfile
import requests
from bisect import bisect_right
from datetime import date, datetime, timedelta
from typing import Dict, Any, Iterable, Optional, List, Tuple
from xml.etree import ElementTree

# Federal Reserve API Endpoints
FED_BASE_URL = "https://www.federalreserve.gov"
NY_FED_API_URL = "https://markets.newyorkfed.org/api"

# Treasury par yields: maturity -> (column of Treasury.gov's file, series of the Fed's H.15 release)
UST_SERIES = {
    "month_1": ("1 Mo", "RIFLGFCM01_N.B"),
    "month_3": ("3 Mo", "RIFLGFCM03_N.B"),
    "month_6": ("6 Mo", "RIFLGFCM06_N.B"),
    "year_1": ("1 Yr", "RIFLGFCY01_N.B"),
    "year_2": ("2 Yr", "RIFLGFCY02_N.B"),
    "year_3": ("3 Yr", "RIFLGFCY03_N.B"),
    "year_5": ("5 Yr", "RIFLGFCY05_N.B"),
    "year_7": ("7 Yr", "RIFLGFCY07_N.B"),
    "year_10": ("10 Yr", "RIFLGFCY10_N.B"),
    "year_20": ("20 Yr", "RIFLGFCY20_N.B"),
    "year_30": ("30 Yr", "RIFLGFCY30_N.B"),
}
TREASURY_MATURITIES = list(UST_SERIES)

# One calendar year per file. Used from 2009: the older files lack yields H.15 has (the 30-year from
# February 2002 to February 2006, the 3-month on three days of December 2008).
TREASURY_GOV_CSV = ("https://home.treasury.gov/resource-center/data-chart-center/interest-rates/"
                    "daily-treasury-rates.csv/{year}/all")
TREASURY_GOV_FIRST_YEAR = 2009
TREASURY_GOV_MAX_YEARS = 5
TREASURY_GOV_SOURCE = "U.S. Treasury, daily par yield curve"
H15_SOURCE = "Federal Reserve, H.15 release"
H6_SOURCE = "Federal Reserve, H.6 release"

# NY Fed reference rates: our key -> the API's field, in percent
REFERENCE_RATE_FIELDS = {
    "rate": "percentRate",
    "percentile_1": "percentPercentile1",
    "percentile_25": "percentPercentile25",
    "percentile_75": "percentPercentile75",
    "percentile_99": "percentPercentile99",
}

# Money supply measures
MONEY_MEASURES = {
    "M1": "M1",
    "M2": "M2",
    "MCU": "currency",
    "MDD": "demand_deposits",
    "MMFGB": "retail_money_market_funds",
    "MDL": "other_liquid_deposits",
    "MDTS": "small_denomination_time_deposits"
}

# Central Bank Holdings types
HOLDING_TYPES = [
    "all_agency", "agency_debts", "mbs", "cmbs",
    "all_treasury", "bills", "notesbonds", "frn", "tips"
]

class FederalReserveError:
    """Error handling wrapper for Federal Reserve API responses"""
    def __init__(self, endpoint: str, error: str, status_code: Optional[int] = None):
        self.endpoint = endpoint
        self.error = error
        self.status_code = status_code
        self.timestamp = int(datetime.now().timestamp())

    def to_dict(self) -> Dict[str, Any]:
        return {
            "success": False,
            "error": self.error,
            "endpoint": self.endpoint,
            "status_code": self.status_code,
            "timestamp": self.timestamp
        }

class SourceError(Exception):
    """A source did not deliver; the message says which and why."""


def _number(value: Any) -> Optional[float]:
    """A published figure; None for a blank, "NA" or "ND" cell. Zero is a figure."""
    try:
        number = float(value)
    except (TypeError, ValueError):
        return None
    return number if math.isfinite(number) else None


def _percent(value: Any) -> Optional[float]:
    """A rate published in percent, as a decimal."""
    number = _number(value)
    return None if number is None else number / 100


def _day(text: str) -> date:
    """A date argument: YYYY-MM-DD (YYYY-MM and YYYY mean the first day)."""
    for fmt in ("%Y-%m-%d", "%Y-%m", "%Y"):
        try:
            return datetime.strptime(str(text).strip(), fmt).date()
        except ValueError:
            continue
    raise ValueError(f"{text!r} is not a date; use YYYY-MM-DD")


class FederalReserveWrapper:
    """Modular Federal Reserve API wrapper with fault tolerance"""

    def __init__(self):
        self.base_url = FED_BASE_URL
        self.ny_fed_url = NY_FED_API_URL
        self.session = requests.Session()
        self.session.headers.update({
            'User-Agent': 'Fincept-Terminal/1.0'
        })

    def _make_request(self, url: str, params: Optional[Dict] = None, timeout: int = 30) -> Dict[str, Any]:
        """Centralized request handler with comprehensive error handling"""
        try:
            response = self.session.get(url, params=params, timeout=timeout)
            response.raise_for_status()

            # Check if response is JSON or CSV
            content_type = response.headers.get('content-type', '')
            if 'json' in content_type.lower():
                return {"success": True, "data": response.json(), "format": "json"}
            else:
                return {"success": True, "data": response.content, "format": "binary"}

        except requests.exceptions.Timeout:
            return {"error": "Request timeout", "timeout": True, "status_code": None}
        except requests.exceptions.ConnectionError:
            return {"error": "Connection error", "connection_error": True, "status_code": None}
        except requests.exceptions.HTTPError as e:
            if response.status_code == 404:
                return {"error": "Data not found", "not_found": True, "status_code": response.status_code}
            else:
                return {"error": f"HTTP error: {e}", "http_error": True, "status_code": response.status_code}
        except requests.exceptions.RequestException as e:
            return {"error": f"Request error: {e}", "request_error": True, "status_code": None}
        except Exception as e:
            return {"error": f"Unexpected error: {e}", "general_error": True, "status_code": None}

    # ===== NY FED REFERENCE RATES =====

    def _reference_rate(self, endpoint: str, path: str, title: str, fields: Dict[str, str], start_date: str,
                        end_date: Optional[str], revisions: bool = False) -> Dict[str, Any]:
        """An NY Fed reference rate, newest first. `fields`: our key -> the API's field in percent."""
        if not end_date:
            end_date = datetime.now().strftime("%Y-%m-%d")

        result = self._make_request(f"{self.ny_fed_url}/rates/{path}/search.json",
                                    {"startDate": start_date, "endDate": end_date})
        if "error" in result:
            return FederalReserveError(endpoint, result['error'], result.get('status_code')).to_dict()
        if result.get("format") != "json":
            return FederalReserveError(endpoint, 'Invalid response format').to_dict()

        ref_rates = (result.get("data") or {}).get("refRates", [])
        if not ref_rates:
            return FederalReserveError(endpoint, f'No {title} data found').to_dict()

        processed_data = []
        for rate_data in ref_rates:
            row = {"date": rate_data.get("effectiveDate")}
            row.update({key: _percent(rate_data.get(name)) for key, name in fields.items()})
            row["volume"] = _number(rate_data.get("volumeInBillions"))
            if revisions:
                row["revision_indicator"] = rate_data.get("revisionIndicator")
            processed_data.append(row)

        return {
            "success": True,
            "endpoint": endpoint,
            "data": processed_data,
            "parameters": {
                "start_date": start_date,
                "end_date": end_date
            },
            "source": "Federal Reserve Bank of New York",
            "total_records": len(processed_data),
            "timestamp": int(datetime.now().timestamp())
        }

    def get_federal_funds_rate(self, start_date: Optional[str] = None, end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get Federal Funds Rate data from NY Fed"""
        try:
            fields = {**REFERENCE_RATE_FIELDS, "target_range_upper": "targetRateTo", "target_range_lower": "targetRateFrom",
                      "intraday_low": "intraDayLow", "intraday_high": "intraDayHigh", "standard_deviation": "stdDeviation"}
            return self._reference_rate('federal_funds_rate', "unsecured/effr", 'federal funds rate', fields,
                                        start_date or "2016-03-01", end_date, revisions=True)
        except Exception as e:
            return FederalReserveError('federal_funds_rate', str(e)).to_dict()

    def get_sofr_rate(self, start_date: Optional[str] = None, end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get Secured Overnight Financing Rate (SOFR) data"""
        try:
            return self._reference_rate('sofr_rate', "secured/sofr", 'SOFR', REFERENCE_RATE_FIELDS,
                                        start_date or "2018-04-02", end_date)  # SOFR start date
        except Exception as e:
            return FederalReserveError('sofr_rate', str(e)).to_dict()

    # ===== PUBLISHED FILES =====

    def _release_file(self, release: str, series: Dict[str, str]) -> Dict[str, Dict[str, str]]:
        """
        {period: {our key: figure as published}} from the XML file of a Fed statistical release.
        `series`: the release's series name -> our key.
        """
        code = release.replace(".", "")
        result = self._make_request(f"{self.base_url}/releases/{code.lower()}/data/FRB_{code.lower()}_xml.zip", timeout=60)
        if "error" in result:
            raise SourceError(f"Federal Reserve {release} release: {result['error']}")
        values: Dict[str, Dict[str, str]] = {}
        try:
            with zipfile.ZipFile(io.BytesIO(result["data"])) as archive, archive.open(f"{code}_data.xml") as fh:
                key = None
                for event, node in ElementTree.iterparse(fh, events=("start", "end")):
                    tag = node.tag.rsplit("}", 1)[-1]
                    if tag == "Series":
                        key = series.get(node.get("SERIES_NAME")) if event == "start" else None
                    if event == "end":
                        # OBS_STATUS "A" is a figure; "ND" marks a day without one.
                        if tag == "Obs" and key and node.get("OBS_STATUS") == "A":
                            values.setdefault(node.get("TIME_PERIOD"), {})[key] = node.get("OBS_VALUE")
                        node.clear()
        except (zipfile.BadZipFile, KeyError, ElementTree.ParseError) as e:
            raise SourceError(f"Federal Reserve {release} release: unexpected file ({e})")
        if not values:
            raise SourceError(f"Federal Reserve {release} release: the file has none of the expected series")
        return values

    def _treasury_gov_year(self, year: int) -> Dict[str, Dict[str, Optional[float]]]:
        """{date: {maturity: rate}} for one calendar year of Treasury.gov's daily par yield curve."""
        result = self._make_request(TREASURY_GOV_CSV.format(year=year),
                                    {"type": "daily_treasury_yield_curve", "field_tdr_date_value": year,
                                     "page": "", "_format": "csv"})
        if result.get("not_found"):
            return {}  # a new year has no file before its first business day
        if "error" in result:
            raise SourceError(f"Treasury.gov: {result['error']}")
        if result.get("format") != "binary":
            raise SourceError("Treasury.gov: unexpected answer")
        rows = list(csv.reader(io.StringIO(result["data"].decode("utf-8-sig", "replace"))))
        header = [cell.strip() for cell in rows[0]] if rows else []
        if header[:1] != ["Date"] or "10 Yr" not in header:
            raise SourceError("Treasury.gov: unexpected answer")
        position = {maturity: header.index(column) for maturity, (column, _) in UST_SERIES.items() if column in header}
        curves = {}
        for row in rows[1:]:
            if len(row) == len(header):
                day = datetime.strptime(row[0].strip(), "%m/%d/%Y").strftime("%Y-%m-%d")
                curves[day] = {m: _percent(row[position[m]]) if m in position else None for m in TREASURY_MATURITIES}
        return curves

    def _ust_yields(self, years: Iterable[int]) -> Tuple[Dict[str, Dict[str, Optional[float]]], str]:
        """
        Treasury par yields by date for at least the given calendar years, and their source.

        Treasury.gov publishes them the same evening. The Fed's H.15 file repeats the same figures a
        business day or two later, complete since 1962: it serves older dates and long spans, and stands
        in when Treasury.gov fails.
        """
        wanted = sorted({year for year in years if year <= date.today().year})
        problem = ""
        if wanted and wanted[0] >= TREASURY_GOV_FIRST_YEAR and len(wanted) <= TREASURY_GOV_MAX_YEARS:
            try:
                curves: Dict[str, Dict[str, Optional[float]]] = {}
                for year in wanted:
                    curves.update(self._treasury_gov_year(year))
                if curves:
                    return curves, TREASURY_GOV_SOURCE
                problem = "Treasury.gov: no yields for this period"
            except SourceError as e:
                problem = str(e)
        try:
            raw = self._release_file("H.15", {name: maturity for maturity, (_, name) in UST_SERIES.items()})
        except SourceError as e:
            raise SourceError(f"{problem}; {e}" if problem else str(e))
        curves = {day: {m: _percent(values.get(m)) for m in TREASURY_MATURITIES} for day, values in raw.items()}
        if problem or not wanted or wanted[-1] != date.today().year:
            return curves, H15_SOURCE
        # A long span up to today: the days H.15 does not have yet come from Treasury.gov.
        try:
            last = max(curves)
            newest = {day: curve for day, curve in self._treasury_gov_year(wanted[-1]).items() if day > last}
        except SourceError:
            newest = {}
        curves.update(newest)
        return curves, f"{H15_SOURCE}; {TREASURY_GOV_SOURCE}" if newest else H15_SOURCE

    # ===== TREASURY RATES ENDPOINT =====

    def get_treasury_rates(self, start_date: Optional[str] = None, end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get daily Treasury par yields (constant maturity) as decimals, oldest first"""
        try:
            # Set default dates
            if not start_date:
                start_date = (datetime.now() - timedelta(days=365)).strftime("%Y-%m-%d")
            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            start, end = _day(start_date), _day(end_date)
            curves, source = self._ust_yields(range(start.year, end.year + 1))
            processed_data = [
                {"date": day, **curves[day]} for day in sorted(curves)
                if start.isoformat() <= day <= end.isoformat() and any(r is not None for r in curves[day].values())
            ]
            if not processed_data:
                return FederalReserveError('treasury_rates',
                                           f'No Treasury yields between {start_date} and {end_date}').to_dict()

            return {
                "success": True,
                "endpoint": "treasury_rates",
                "data": processed_data,
                "parameters": {
                    "start_date": start_date,
                    "end_date": end_date
                },
                "source": source,
                "total_records": len(processed_data),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return FederalReserveError('treasury_rates', str(e)).to_dict()

    # ===== YIELD CURVE ENDPOINT =====

    def get_yield_curve(self, date: Optional[str] = None) -> Dict[str, Any]:
        """Get yield curve data for specific date(s): the curve of each date, or of the last business day before it"""
        try:
            if not date:
                # Default to latest available date
                date = datetime.now().strftime("%Y-%m-%d")

            today = datetime.now().date()
            days = [min(_day(d), today) for d in date.split(",") if d.strip()]
            # Early in January the last business day before a date lies in the year before.
            curves, source = self._ust_yields({y for d in days for y in (d.year, (d - timedelta(days=10)).year)})
            known = sorted(day for day in curves if any(r is not None for r in curves[day].values()))
            positions = [bisect_right(known, d.isoformat()) for d in days]
            nearest = sorted({known[p - 1] for p in positions if p})
            if not nearest:
                return FederalReserveError('yield_curve', 'No valid dates found').to_dict()

            processed_data = [
                {"date": day, "maturity": maturity, "rate": curves[day][maturity]}
                for day in nearest for maturity in sorted(TREASURY_MATURITIES)
            ]

            return {
                "success": True,
                "endpoint": "yield_curve",
                "data": processed_data,
                "parameters": {
                    "date": date
                },
                "source": source,
                "total_records": len(processed_data),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return FederalReserveError('yield_curve', str(e)).to_dict()

    # ===== MONEY MEASURES ENDPOINT =====

    def _h6_values(self) -> Dict[str, Dict[str, str]]:
        """{period: {series: figure}} of the H.6 release, USD billions. "M2" is seasonally adjusted, "M2_N" is not."""
        names = [f"{measure}{suffix}" for measure in MONEY_MEASURES for suffix in ("", "_N")]
        try:
            return self._release_file("H.6", {f"{name}.M": name for name in names})
        except SourceError as release_error:
            # The Data Download Program serves the same figures until it closes.
            result = self._make_request(
                f"{self.base_url}/datadownload/Output.aspx?rel=H6&series=798e2796917702a5f8423426ba7e6b42"
                "&lastobs=&from=&to=&filetype=csv&label=include&layout=seriescolumn&type=package"
            )
            rows = []
            if "error" not in result and result.get("format") == "binary":
                rows = list(csv.reader(io.StringIO(result["data"].decode("utf-8-sig", "replace"))))
            start = next((i for i, row in enumerate(rows) if row[:1] == ["Time Period"]), None)
            if start is None or any(f"{name}.M" not in rows[start] for name in names):
                raise release_error
            position = {name: rows[start].index(f"{name}.M") for name in names}
            return {row[0]: {name: row[i] for name, i in position.items()}
                    for row in rows[start + 1:] if len(row) == len(rows[start])}

    def get_money_measures(self, start_date: Optional[str] = None, end_date: Optional[str] = None, adjusted: bool = True) -> Dict[str, Any]:
        """Get Money Supply Measures (M1, M2) data, USD billions; seasonally adjusted unless adjusted is False"""
        try:
            # Set default dates
            if not start_date:
                start_date = (datetime.now() - timedelta(days=10*365)).strftime("%Y-%m-%d")
            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            first, last = _day(start_date).isoformat(), _day(end_date).isoformat()
            suffix = "" if adjusted else "_N"
            processed_data = []
            for period, values in sorted(self._h6_values().items()):
                month = f"{period[:7]}-01"
                if first <= month <= last:
                    row = {name: _number(values.get(measure + suffix)) for measure, name in MONEY_MEASURES.items()}
                    processed_data.append({"month": month, **row})
            if not processed_data:
                return FederalReserveError('money_measures',
                                           f'No money supply figures between {start_date} and {end_date}').to_dict()

            return {
                "success": True,
                "endpoint": "money_measures",
                "data": processed_data,
                "parameters": {
                    "start_date": start_date,
                    "end_date": end_date,
                    "adjusted": adjusted
                },
                "seasonally_adjusted": adjusted,
                "unit": "USD billions",
                "source": H6_SOURCE,
                "total_records": len(processed_data),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return FederalReserveError('money_measures', str(e)).to_dict()

    # ===== CENTRAL BANK HOLDINGS ENDPOINT =====

    def get_central_bank_holdings(self, holding_type: str = "all_treasury", summary: bool = False,
                                 date: Optional[str] = None) -> Dict[str, Any]:
        """Get Federal Reserve Central Bank Holdings (SOMA - System Open Market Account).

        Source: NY Fed Markets API /soma/summary.json (weekly, as of each Wednesday).
        Values are USD billions. `data` rows: {date, bills, notes_bonds, tips, frn, mbs, cmbs,
        agencies, tips_inflation_compensation, total}.

        Args:
            holding_type: all_treasury (default, every asset class) or one of
                          all_agency/agency_debts/mbs/cmbs/bills/notesbonds/frn/tips - narrows the
                          columns to that class plus the total
            summary:      True returns only the latest weekly observation
            date:         YYYY-MM-DD - return just that as-of date (nearest earlier week);
                          default is the last 5 years of weekly rows
        """
        try:
            if holding_type not in HOLDING_TYPES:
                return FederalReserveError('central_bank_holdings', f'Invalid holding type: {holding_type}').to_dict()

            result = self._make_request(f"{self.ny_fed_url}/soma/summary.json")
            if "error" in result:
                return FederalReserveError('central_bank_holdings', result["error"], result.get("status_code")).to_dict()

            payload = result.get("data") or {}
            raw_rows = (payload.get("soma") or {}).get("summary") or []
            if not raw_rows:
                return FederalReserveError('central_bank_holdings', 'NY Fed SOMA summary returned no data').to_dict()

            def to_billions(value):
                try:
                    return round(float(value) / 1e9, 3) if value not in (None, "") else None
                except (TypeError, ValueError):
                    return None

            rows = []
            for r in raw_rows:
                rows.append({
                    "date": r.get("asOfDate"),
                    "bills": to_billions(r.get("bills")),
                    "notes_bonds": to_billions(r.get("notesbonds")),
                    "tips": to_billions(r.get("tips")),
                    "frn": to_billions(r.get("frn")),
                    "mbs": to_billions(r.get("mbs")),
                    "cmbs": to_billions(r.get("cmbs")),
                    "agencies": to_billions(r.get("agencies")),
                    "tips_inflation_compensation": to_billions(r.get("tipsInflationCompensation")),
                    "total": to_billions(r.get("total")),
                })
            rows.sort(key=lambda row: row["date"] or "")

            if date:
                rows = [row for row in rows if row["date"] and row["date"] <= date][-1:]
            elif summary:
                rows = rows[-1:]
            else:
                rows = rows[-260:]

            columns_by_type = {
                "all_treasury": None,
                "bills": ["bills"],
                "notesbonds": ["notes_bonds"],
                "frn": ["frn"],
                "tips": ["tips", "tips_inflation_compensation"],
                "mbs": ["mbs"],
                "cmbs": ["cmbs"],
                "agency_debts": ["agencies"],
                "all_agency": ["agencies", "mbs", "cmbs"],
            }
            keep = columns_by_type.get(holding_type)
            if keep:
                rows = [{k: row[k] for k in ["date"] + keep + ["total"]} for row in rows]

            return {
                "success": True,
                "endpoint": "central_bank_holdings",
                "data": rows,
                "unit": "USD billions",
                "parameters": {
                    "holding_type": holding_type,
                    "summary": summary,
                    "date": date
                },
                "total_records": len(rows),
                "timestamp": int(datetime.now().timestamp())
            }

        except Exception as e:
            return FederalReserveError('central_bank_holdings', str(e)).to_dict()

    # ===== OVERNIGHT BANK FUNDING RATE ENDPOINT =====

    def get_overnight_bank_funding_rate(self, start_date: Optional[str] = None, end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get Overnight Bank Funding Rate data"""
        try:
            # Set default dates
            if not start_date:
                start_date = (datetime.now() - timedelta(days=365)).strftime("%Y-%m-%d")
            if not end_date:
                end_date = datetime.now().strftime("%Y-%m-%d")

            return self._reference_rate('overnight_bank_funding_rate', "unsecured/obfr", 'overnight bank funding rate',
                                        REFERENCE_RATE_FIELDS, start_date, end_date)

        except Exception as e:
            return FederalReserveError('overnight_bank_funding_rate', str(e)).to_dict()

    # ===== COMPOSITE METHODS =====

    def get_comprehensive_monetary_data(self, start_date: Optional[str] = None, end_date: Optional[str] = None) -> Dict[str, Any]:
        """Get comprehensive monetary data from multiple endpoints"""
        result = {
            "success": True,
            "start_date": start_date,
            "end_date": end_date,
            "timestamp": int(datetime.now().timestamp()),
            "endpoints": {},
            "failed_endpoints": []
        }

        # Define endpoints to try
        endpoints = [
            ('federal_funds_rate', lambda: self.get_federal_funds_rate(start_date, end_date)),
            ('sofr_rate', lambda: self.get_sofr_rate(start_date, end_date)),
            ('treasury_rates', lambda: self.get_treasury_rates(start_date, end_date)),
            ('money_measures', lambda: self.get_money_measures(start_date, end_date))
        ]

        overall_success = False

        for endpoint_name, endpoint_func in endpoints:
            try:
                endpoint_result = endpoint_func()
                result["endpoints"][endpoint_name] = endpoint_result

                if endpoint_result.get("success"):
                    overall_success = True
                else:
                    result["failed_endpoints"].append({
                        "endpoint": endpoint_name,
                        "error": endpoint_result.get("error", "Unknown error")
                    })

            except Exception as e:
                result["failed_endpoints"].append({
                    "endpoint": endpoint_name,
                    "error": str(e)
                })

        result["success"] = overall_success
        return result

    def get_market_overview(self) -> Dict[str, Any]:
        """Get current market overview with key rates"""
        result = {
            "success": True,
            "timestamp": int(datetime.now().timestamp()),
            "endpoints": {},
            "failed_endpoints": []
        }

        # Get recent data for key rates
        end_date = datetime.now().strftime("%Y-%m-%d")
        start_date = (datetime.now() - timedelta(days=7)).strftime("%Y-%m-%d")

        endpoints = [
            ('federal_funds_rate', lambda: self.get_federal_funds_rate(start_date, end_date)),
            ('sofr_rate', lambda: self.get_sofr_rate(start_date, end_date)),
            ('treasury_rates', lambda: self.get_treasury_rates(start_date, end_date))
        ]

        overall_success = False

        for endpoint_name, endpoint_func in endpoints:
            try:
                endpoint_result = endpoint_func()
                result["endpoints"][endpoint_name] = endpoint_result

                if endpoint_result.get("success"):
                    overall_success = True
                else:
                    result["failed_endpoints"].append({
                        "endpoint": endpoint_name,
                        "error": endpoint_result.get("error", "Unknown error")
                    })

            except Exception as e:
                result["failed_endpoints"].append({
                    "endpoint": endpoint_name,
                    "error": str(e)
                })

        result["success"] = overall_success
        return result

# ===== CLI INTERFACE =====

def _json_safe(obj: Any) -> Any:
    """Replace NaN / +-Inf (pandas gaps) with None. json.dumps writes them as bare NaN / Infinity,
    which is not JSON: the terminal's parser rejected the whole money_measures payload because of
    one empty cell."""
    if isinstance(obj, float):
        return obj if math.isfinite(obj) else None
    if isinstance(obj, dict):
        return {k: _json_safe(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_json_safe(v) for v in obj]
    return obj


def main():
    """CLI interface for Federal Reserve Data Fetcher"""
    if len(sys.argv) < 2:
        print(json.dumps({
            "error": "Usage: python federal_reserve_data.py <command> <args>",
            "available_commands": [
                "federal_funds_rate [start_date] [end_date]",
                "sofr_rate [start_date] [end_date]",
                "treasury_rates [start_date] [end_date]",
                "yield_curve [date]",
                "money_measures [start_date] [end_date] [adjusted]",
                "central_bank_holdings [holding_type] [summary] [date]",
                "overnight_bank_funding_rate [start_date] [end_date]",
                "comprehensive_monetary_data [start_date] [end_date]",
                "market_overview"
            ],
            "note": "No API key required - Federal Reserve data is publicly available"
        }))
        sys.exit(1)

    command = sys.argv[1]
    wrapper = FederalReserveWrapper()

    try:
        if command == "federal_funds_rate":
            start_date = sys.argv[2] if len(sys.argv) > 2 else None
            end_date = sys.argv[3] if len(sys.argv) > 3 else None
            result = wrapper.get_federal_funds_rate(start_date, end_date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "sofr_rate":
            start_date = sys.argv[2] if len(sys.argv) > 2 else None
            end_date = sys.argv[3] if len(sys.argv) > 3 else None
            result = wrapper.get_sofr_rate(start_date, end_date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "treasury_rates":
            start_date = sys.argv[2] if len(sys.argv) > 2 else None
            end_date = sys.argv[3] if len(sys.argv) > 3 else None
            result = wrapper.get_treasury_rates(start_date, end_date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "yield_curve":
            date = sys.argv[2] if len(sys.argv) > 2 else None
            result = wrapper.get_yield_curve(date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "money_measures":
            start_date = sys.argv[2] if len(sys.argv) > 2 else None
            end_date = sys.argv[3] if len(sys.argv) > 3 else None
            adjusted = sys.argv[4].lower() == "true" if len(sys.argv) > 4 else True
            result = wrapper.get_money_measures(start_date, end_date, adjusted)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "central_bank_holdings":
            holding_type = sys.argv[2] if len(sys.argv) > 2 else "all_treasury"
            summary = sys.argv[3].lower() == "true" if len(sys.argv) > 3 else False
            date = sys.argv[4] if len(sys.argv) > 4 else None
            result = wrapper.get_central_bank_holdings(holding_type, summary, date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "overnight_bank_funding_rate":
            start_date = sys.argv[2] if len(sys.argv) > 2 else None
            end_date = sys.argv[3] if len(sys.argv) > 3 else None
            result = wrapper.get_overnight_bank_funding_rate(start_date, end_date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "comprehensive_monetary_data":
            start_date = sys.argv[2] if len(sys.argv) > 2 else None
            end_date = sys.argv[3] if len(sys.argv) > 3 else None
            result = wrapper.get_comprehensive_monetary_data(start_date, end_date)
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        elif command == "market_overview":
            result = wrapper.get_market_overview()
            print(json.dumps(_json_safe(result), indent=2, allow_nan=False))

        else:
            print(json.dumps({
                "error": f"Unknown command: {command}",
                "available_commands": [
                    "federal_funds_rate [start_date] [end_date]",
                    "sofr_rate [start_date] [end_date]",
                    "treasury_rates [start_date] [end_date]",
                    "yield_curve [date]",
                    "money_measures [start_date] [end_date] [adjusted]",
                    "central_bank_holdings [holding_type] [summary] [date]",
                    "overnight_bank_funding_rate [start_date] [end_date]",
                    "comprehensive_monetary_data [start_date] [end_date]",
                    "market_overview"
                ]
            }))
            sys.exit(1)

    except KeyboardInterrupt:
        print(json.dumps({"error": "Operation cancelled by user"}))
        sys.exit(1)
    except Exception as e:
        print(json.dumps({"error": f"Unexpected error: {str(e)}"}))
        sys.exit(1)

if __name__ == "__main__":
    main()